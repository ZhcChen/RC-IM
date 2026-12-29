import Foundation
import Combine

#if canImport(Speech)
import Speech
#endif

// MARK: - 模型

/// 语音转文字可选的识别语言（对照需求：西班牙语 / 简体中文 / 英语）。
/// 名称是各语言自称，不随界面语言变化。
public enum VoiceTranscriptionLanguage: String, CaseIterable, Identifiable, Equatable, Sendable {
    case spanish
    case chinese
    case english

    public var id: String { rawValue }

    public var displayName: String {
        switch self {
        case .spanish: "Español"
        case .chinese: RedCodeL10n.string("media_voice_lang_chinese")
        case .english: "English"
        }
    }

    /// 候选 locale，按优先级排列：西语先 es-MX，设备不支持再试 es-ES。
    public var localeCandidates: [String] {
        switch self {
        case .spanish: ["es-MX", "es-ES"]
        case .chinese: ["zh-CN"]
        case .english: ["en-US"]
        }
    }

    /// 默认识别语言：跟随界面语言；界面是其它语言时用英语。
    public static func defaultFor(interfaceLanguage: AppLanguage) -> VoiceTranscriptionLanguage {
        switch interfaceLanguage {
        case .spanish: .spanish
        case .simplifiedChinese, .traditionalChinese: .chinese
        default: .english
        }
    }
}

public enum VoiceTranscriptionAuthorization: Equatable, Sendable {
    case notDetermined
    case authorized
    case denied
    case restricted
}

/// 转文字入口当前是否可用。`unsupportedOffline` / `notAuthorized` 时覆盖层置灰并给出提示，绝不回退到联网识别。
public enum VoiceTranscriptionAvailability: Equatable, Sendable {
    case available(localeIdentifier: String)
    case unsupportedOffline
    case notAuthorized

    public var isUsable: Bool {
        if case .available = self { return true }
        return false
    }

    public var localeIdentifier: String? {
        if case .available(let id) = self { return id }
        return nil
    }
}

public enum VoiceTranscriptionError: Error, Equatable, Sendable {
    /// 设备或该语言不支持离线识别。
    case unsupportedOffline
    case notAuthorized
    case recognizerUnavailable
    case emptyResult
    case cancelled
    case failed(String)
}

public enum VoiceTranscriptionPolicy {
    /// 为语言挑选第一个“支持离线识别”的 locale；都不支持返回 nil。
    public static func resolveLocale(
        for language: VoiceTranscriptionLanguage,
        supportsOnDevice: (String) -> Bool
    ) -> String? {
        language.localeCandidates.first(where: supportsOnDevice)
    }

    public static func availability(
        language: VoiceTranscriptionLanguage,
        authorization: VoiceTranscriptionAuthorization,
        supportsOnDevice: (String) -> Bool
    ) -> VoiceTranscriptionAvailability {
        if authorization == .denied || authorization == .restricted { return .notAuthorized }
        guard let locale = resolveLocale(for: language, supportsOnDevice: supportsOnDevice) else {
            return .unsupportedOffline
        }
        return .available(localeIdentifier: locale)
    }
}

/// 把识别结果并入输入框草稿（对照 Android `sendVoiceTranscription` 的合并规则，但这里只填入、不发送）。
public enum VoiceTranscriptMerger {
    public static func merge(draft: String, transcript: String) -> String {
        let normalized = transcript.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !normalized.isEmpty else { return draft }
        if draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return normalized }
        let trimmedDraft = draft.replacingOccurrences(of: "\\s+$", with: "", options: .regularExpression)
        return trimmedDraft + " " + normalized
    }
}

// MARK: - 协议

/// 离线语音转文字。实现必须只做设备端识别；不支持时抛 `unsupportedOffline`，不得联网回退。
public protocol VoiceTranscribing: Sendable {
    func authorization() -> VoiceTranscriptionAuthorization
    func requestAuthorization() async -> VoiceTranscriptionAuthorization
    func supportsOnDeviceRecognition(localeIdentifier: String) -> Bool
    func transcribe(fileURL: URL, localeIdentifier: String) async throws -> String
}

// MARK: - 控制器

public enum VoiceTranscriptionPhase: Equatable, Sendable {
    case idle
    case transcribing
    case failed(String)
}

/// 转文字流程控制：语言选择（持久化）、可用性、一次识别的状态与错误文案。
@MainActor
public final class VoiceTranscriptionController: ObservableObject {
    public static let defaultsKey = "redcode.voice_transcription_language"

    @Published public private(set) var language: VoiceTranscriptionLanguage
    @Published public private(set) var availability: VoiceTranscriptionAvailability
    @Published public private(set) var phase: VoiceTranscriptionPhase = .idle

    private let transcriber: any VoiceTranscribing
    private let defaults: UserDefaults
    private var current: Task<String?, Never>?

    public init(
        transcriber: any VoiceTranscribing,
        defaults: UserDefaults = .standard,
        interfaceLanguage: AppLanguage? = nil
    ) {
        self.transcriber = transcriber
        self.defaults = defaults
        let initial = defaults.string(forKey: Self.defaultsKey).flatMap(VoiceTranscriptionLanguage.init(rawValue:))
            ?? VoiceTranscriptionLanguage.defaultFor(interfaceLanguage: interfaceLanguage ?? RedCodeL10n.effectiveLanguage)
        self.language = initial
        self.availability = Self.computeAvailability(transcriber: transcriber, language: initial)
    }

    public var isTranscribing: Bool { phase == .transcribing }

    /// 未授权 / 不支持离线时覆盖层上展示的本地化原因；可用时为 nil。
    public var unavailableReason: String? {
        switch availability {
        case .available: nil
        case .unsupportedOffline: RedCodeL10n.string("media_transcribe_unsupported")
        case .notAuthorized: RedCodeL10n.string("media_transcribe_not_authorized")
        }
    }

    public func refreshAvailability() {
        availability = Self.computeAvailability(transcriber: transcriber, language: language)
    }

    public func select(_ language: VoiceTranscriptionLanguage) {
        self.language = language
        defaults.set(language.rawValue, forKey: Self.defaultsKey)
        refreshAvailability()
    }

    public func clearFailure() {
        if case .failed = phase { phase = .idle }
    }

    /// 取消进行中的识别（用户点取消 / 离开页面）。
    public func cancel() {
        current?.cancel()
        current = nil
        if phase == .transcribing { phase = .idle }
    }

    /// 离线识别录音文件。成功返回去空白后的文本；失败/空结果/取消返回 nil，`phase` 反映原因（取消为 idle）。
    @discardableResult
    public func transcribe(fileURL: URL) async -> String? {
        current?.cancel()
        let task = Task { [weak self] () -> String? in
            guard let self else { return nil }
            return await self.run(fileURL: fileURL)
        }
        current = task
        let result = await task.value
        if current == task { current = nil }
        return result
    }

    private func run(fileURL: URL) async -> String? {
        refreshAvailability()
        guard case .available(let locale) = availability else {
            fail(availability == .notAuthorized ? .notAuthorized : .unsupportedOffline)
            return nil
        }
        phase = .transcribing
        if transcriber.authorization() == .notDetermined {
            let granted = await transcriber.requestAuthorization()
            if Task.isCancelled { phase = .idle; return nil }
            guard granted == .authorized else {
                refreshAvailability()
                fail(.notAuthorized)
                return nil
            }
            refreshAvailability()
        }
        do {
            let text = try await transcriber.transcribe(fileURL: fileURL, localeIdentifier: locale)
            if Task.isCancelled { phase = .idle; return nil }
            let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !trimmed.isEmpty else {
                fail(.emptyResult)
                return nil
            }
            phase = .idle
            return trimmed
        } catch {
            if Task.isCancelled || Self.isCancellation(error) {
                phase = .idle
                return nil
            }
            fail((error as? VoiceTranscriptionError) ?? .failed(RedCodeUserText.message(for: error)))
            return nil
        }
    }

    private func fail(_ error: VoiceTranscriptionError) {
        phase = .failed(Self.message(for: error))
    }

    static func message(for error: VoiceTranscriptionError) -> String {
        switch error {
        case .unsupportedOffline: RedCodeL10n.string("media_transcribe_unsupported")
        case .notAuthorized: RedCodeL10n.string("media_transcribe_not_authorized")
        case .emptyResult: RedCodeL10n.string("media_transcribe_empty")
        case .recognizerUnavailable, .failed: RedCodeL10n.string("media_transcribe_failed")
        case .cancelled: RedCodeL10n.string("media_transcribe_cancelled")
        }
    }

    private static func isCancellation(_ error: Error) -> Bool {
        error is CancellationError || (error as? VoiceTranscriptionError) == .cancelled
    }

    private static func computeAvailability(
        transcriber: any VoiceTranscribing,
        language: VoiceTranscriptionLanguage
    ) -> VoiceTranscriptionAvailability {
        VoiceTranscriptionPolicy.availability(
            language: language,
            authorization: transcriber.authorization(),
            supportsOnDevice: { transcriber.supportsOnDeviceRecognition(localeIdentifier: $0) }
        )
    }
}

// MARK: - Apple 系统离线识别

#if canImport(Speech)
/// 使用 Apple `SFSpeechRecognizer` 的设备端识别：`requiresOnDeviceRecognition = true`，
/// 设备/语言不支持离线时直接抛 `unsupportedOffline`，不会走联网识别。
public struct AppleOnDeviceVoiceTranscriber: VoiceTranscribing {
    public init() {}

    public func authorization() -> VoiceTranscriptionAuthorization {
        Self.map(SFSpeechRecognizer.authorizationStatus())
    }

    public func requestAuthorization() async -> VoiceTranscriptionAuthorization {
        await withCheckedContinuation { continuation in
            SFSpeechRecognizer.requestAuthorization { status in
                continuation.resume(returning: Self.map(status))
            }
        }
    }

    public func supportsOnDeviceRecognition(localeIdentifier: String) -> Bool {
        SFSpeechRecognizer(locale: Locale(identifier: localeIdentifier))?.supportsOnDeviceRecognition ?? false
    }

    public func transcribe(fileURL: URL, localeIdentifier: String) async throws -> String {
        guard authorization() == .authorized else { throw VoiceTranscriptionError.notAuthorized }
        guard let recognizer = SFSpeechRecognizer(locale: Locale(identifier: localeIdentifier)),
              recognizer.supportsOnDeviceRecognition else {
            throw VoiceTranscriptionError.unsupportedOffline
        }
        guard recognizer.isAvailable else { throw VoiceTranscriptionError.recognizerUnavailable }

        let request = SFSpeechURLRecognitionRequest(url: fileURL)
        request.requiresOnDeviceRecognition = true
        request.shouldReportPartialResults = false

        let session = RecognitionSession()
        return try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<String, Error>) in
                session.start(recognizer: recognizer, request: request, continuation: continuation)
            }
        } onCancel: {
            session.cancel()
        }
    }

    static func map(_ status: SFSpeechRecognizerAuthorizationStatus) -> VoiceTranscriptionAuthorization {
        switch status {
        case .notDetermined: .notDetermined
        case .authorized: .authorized
        case .denied: .denied
        case .restricted: .restricted
        @unknown default: .denied
        }
    }
}

/// 一次识别的会话：保证 continuation 只恢复一次，并处理“取消早于 start”的竞态。
private final class RecognitionSession: @unchecked Sendable {
    private let lock = NSLock()
    private var task: SFSpeechRecognitionTask?
    private var continuation: CheckedContinuation<String, Error>?
    private var finished = false
    private var cancelled = false

    func start(
        recognizer: SFSpeechRecognizer,
        request: SFSpeechURLRecognitionRequest,
        continuation: CheckedContinuation<String, Error>
    ) {
        lock.lock()
        if cancelled {
            finished = true
            lock.unlock()
            continuation.resume(throwing: CancellationError())
            return
        }
        self.continuation = continuation
        lock.unlock()

        let recognitionTask = recognizer.recognitionTask(with: request) { [self] result, error in
            if let error {
                // 没检测到语音（kAFAssistantErrorDomain 1110）按空结果处理，由上层给出“未识别到语音”提示。
                let nsError = error as NSError
                if nsError.domain == "kAFAssistantErrorDomain", nsError.code == 1110 {
                    finish(.success(""))
                } else {
                    finish(.failure(error))
                }
            } else if let result, result.isFinal {
                finish(.success(result.bestTranscription.formattedString))
            }
        }
        lock.lock()
        task = recognitionTask
        let shouldCancel = cancelled
        lock.unlock()
        if shouldCancel { recognitionTask.cancel() }
    }

    func cancel() {
        lock.lock()
        cancelled = true
        let task = self.task
        lock.unlock()
        task?.cancel()
        finish(.failure(CancellationError()))
    }

    private func finish(_ result: Result<String, Error>) {
        lock.lock()
        guard !finished, let continuation else {
            lock.unlock()
            return
        }
        finished = true
        self.continuation = nil
        lock.unlock()
        continuation.resume(with: result)
    }
}
#endif
