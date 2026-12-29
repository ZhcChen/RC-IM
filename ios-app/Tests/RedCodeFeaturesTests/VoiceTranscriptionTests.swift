import XCTest
import CoreGraphics
@testable import RedCodeFeatures
@testable import RedCodeStorage

/// 假的离线识别器：可配置授权状态、支持离线的 locale、识别结果/错误，记录调用。
private final class FakeTranscriber: VoiceTranscribing, @unchecked Sendable {
    private let lock = NSLock()
    private var _authorization: VoiceTranscriptionAuthorization
    var onDeviceLocales: Set<String>
    var grantOnRequest: VoiceTranscriptionAuthorization = .authorized
    var result: Result<String, Error> = .success("hola mundo")
    var suspendUntilCancelled = false

    private(set) var transcribeCalls: [(URL, String)] = []
    private(set) var requestCount = 0

    init(authorization: VoiceTranscriptionAuthorization = .authorized, onDeviceLocales: Set<String> = ["es-MX", "zh-CN", "en-US"]) {
        _authorization = authorization
        self.onDeviceLocales = onDeviceLocales
    }

    func authorization() -> VoiceTranscriptionAuthorization {
        lock.withLock { _authorization }
    }

    func requestAuthorization() async -> VoiceTranscriptionAuthorization {
        lock.withLock {
            requestCount += 1
            _authorization = grantOnRequest
            return grantOnRequest
        }
    }

    func supportsOnDeviceRecognition(localeIdentifier: String) -> Bool {
        onDeviceLocales.contains(localeIdentifier)
    }

    func transcribe(fileURL: URL, localeIdentifier: String) async throws -> String {
        lock.withLock { transcribeCalls.append((fileURL, localeIdentifier)) }
        if suspendUntilCancelled {
            while true {
                try Task.checkCancellation()
                try await Task.sleep(nanoseconds: 5_000_000)
            }
        }
        return try result.get()
    }
}

@MainActor
final class VoiceTranscriptionTests: XCTestCase {
    private let url = URL(fileURLWithPath: "/tmp/voice.m4a")

    private func makeDefaults() -> UserDefaults {
        let name = UserDefaults.testSuiteName("voice-transcription-tests-")
        let defaults = UserDefaults(suiteName: name)!
        UserDefaults.removeTestSuite(name)
        return defaults
    }

    private func makeController(_ fake: FakeTranscriber, defaults: UserDefaults? = nil, ui: AppLanguage = .spanish) -> VoiceTranscriptionController {
        VoiceTranscriptionController(transcriber: fake, defaults: defaults ?? makeDefaults(), interfaceLanguage: ui)
    }

    // MARK: 语言与 locale 选择

    func testDefaultLanguageFollowsInterfaceLanguage() {
        XCTAssertEqual(VoiceTranscriptionLanguage.defaultFor(interfaceLanguage: .spanish), .spanish)
        XCTAssertEqual(VoiceTranscriptionLanguage.defaultFor(interfaceLanguage: .simplifiedChinese), .chinese)
        XCTAssertEqual(VoiceTranscriptionLanguage.defaultFor(interfaceLanguage: .english), .english)
        XCTAssertEqual(VoiceTranscriptionLanguage.defaultFor(interfaceLanguage: .japanese), .english)
    }

    func testSpanishPrefersMexicoThenFallsBackToSpain() {
        XCTAssertEqual(
            VoiceTranscriptionPolicy.resolveLocale(for: .spanish, supportsOnDevice: { ["es-MX", "es-ES"].contains($0) }),
            "es-MX"
        )
        XCTAssertEqual(
            VoiceTranscriptionPolicy.resolveLocale(for: .spanish, supportsOnDevice: { $0 == "es-ES" }),
            "es-ES"
        )
        XCTAssertNil(VoiceTranscriptionPolicy.resolveLocale(for: .spanish, supportsOnDevice: { _ in false }))
        XCTAssertEqual(VoiceTranscriptionPolicy.resolveLocale(for: .chinese, supportsOnDevice: { $0 == "zh-CN" }), "zh-CN")
        XCTAssertEqual(VoiceTranscriptionPolicy.resolveLocale(for: .english, supportsOnDevice: { $0 == "en-US" }), "en-US")
    }

    func testAvailabilityMatrix() {
        let all: (String) -> Bool = { _ in true }
        let none: (String) -> Bool = { _ in false }
        XCTAssertEqual(VoiceTranscriptionPolicy.availability(language: .spanish, authorization: .authorized, supportsOnDevice: all), .available(localeIdentifier: "es-MX"))
        XCTAssertEqual(VoiceTranscriptionPolicy.availability(language: .spanish, authorization: .notDetermined, supportsOnDevice: all), .available(localeIdentifier: "es-MX"))
        XCTAssertEqual(VoiceTranscriptionPolicy.availability(language: .spanish, authorization: .denied, supportsOnDevice: all), .notAuthorized)
        XCTAssertEqual(VoiceTranscriptionPolicy.availability(language: .english, authorization: .restricted, supportsOnDevice: all), .notAuthorized)
        XCTAssertEqual(VoiceTranscriptionPolicy.availability(language: .chinese, authorization: .authorized, supportsOnDevice: none), .unsupportedOffline)
    }

    func testSelectingLanguagePersistsAndUpdatesAvailability() {
        let defaults = makeDefaults()
        let fake = FakeTranscriber(onDeviceLocales: ["es-MX", "en-US"])
        let controller = makeController(fake, defaults: defaults)
        XCTAssertEqual(controller.language, .spanish)
        XCTAssertTrue(controller.availability.isUsable)

        controller.select(.chinese)
        XCTAssertEqual(controller.availability, .unsupportedOffline)
        XCTAssertNotNil(controller.unavailableReason)

        let reloaded = makeController(fake, defaults: defaults, ui: .english)
        XCTAssertEqual(reloaded.language, .chinese, "已选语言持久化，优先于界面语言")
    }

    // MARK: 不支持离线 / 未授权：置灰且绝不调用识别器

    func testUnsupportedOfflineNeverCallsRecognizer() async {
        let fake = FakeTranscriber(onDeviceLocales: [])
        let controller = makeController(fake)
        XCTAssertEqual(controller.availability, .unsupportedOffline)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertNil(text)
        XCTAssertTrue(fake.transcribeCalls.isEmpty, "不支持离线时不得回退到联网识别")
        XCTAssertEqual(controller.phase, .failed(RedCodeL10n.string("media_transcribe_unsupported")))
    }

    func testDeniedAuthorizationNeverCallsRecognizerNorPrompts() async {
        let fake = FakeTranscriber(authorization: .denied)
        let controller = makeController(fake)
        XCTAssertEqual(controller.availability, .notAuthorized)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertNil(text)
        XCTAssertTrue(fake.transcribeCalls.isEmpty)
        XCTAssertEqual(fake.requestCount, 0)
        XCTAssertEqual(controller.phase, .failed(RedCodeL10n.string("media_transcribe_not_authorized")))
    }

    func testNotDeterminedRequestsAuthorizationThenTranscribes() async {
        let fake = FakeTranscriber(authorization: .notDetermined)
        let controller = makeController(fake)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertEqual(text, "hola mundo")
        XCTAssertEqual(fake.requestCount, 1)
        XCTAssertEqual(fake.transcribeCalls.count, 1)
        XCTAssertEqual(controller.phase, .idle)
    }

    func testUserRefusesAuthorizationPromptFailsWithoutRecognizing() async {
        let fake = FakeTranscriber(authorization: .notDetermined)
        fake.grantOnRequest = .denied
        let controller = makeController(fake)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertNil(text)
        XCTAssertTrue(fake.transcribeCalls.isEmpty)
        XCTAssertEqual(controller.phase, .failed(RedCodeL10n.string("media_transcribe_not_authorized")))
        XCTAssertEqual(controller.availability, .notAuthorized)
    }

    // MARK: 结果

    func testSuccessfulResultIsTrimmedAndUsesResolvedLocale() async {
        let fake = FakeTranscriber(onDeviceLocales: ["es-ES"])
        fake.result = .success("  hola\n")
        let controller = makeController(fake)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertEqual(text, "hola")
        XCTAssertEqual(fake.transcribeCalls.first?.1, "es-ES", "es-MX 不支持离线时兜底 es-ES")
        XCTAssertEqual(fake.transcribeCalls.first?.0, url)
    }

    func testEmptyResultShowsEmptyHint() async {
        let fake = FakeTranscriber()
        fake.result = .success("   \n")
        let controller = makeController(fake)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertNil(text)
        XCTAssertEqual(controller.phase, .failed(RedCodeL10n.string("media_transcribe_empty")))
    }

    func testRecognizerErrorShowsGenericFailure() async {
        struct Boom: Error {}
        let fake = FakeTranscriber()
        fake.result = .failure(Boom())
        let controller = makeController(fake)
        let text = await controller.transcribe(fileURL: url)
        XCTAssertNil(text)
        XCTAssertEqual(controller.phase, .failed(RedCodeL10n.string("media_transcribe_failed")))
        controller.clearFailure()
        XCTAssertEqual(controller.phase, .idle)
    }

    func testUnsupportedOfflineErrorFromRecognizerIsMapped() async {
        let fake = FakeTranscriber()
        fake.result = .failure(VoiceTranscriptionError.unsupportedOffline)
        let controller = makeController(fake)
        _ = await controller.transcribe(fileURL: url)
        XCTAssertEqual(controller.phase, .failed(RedCodeL10n.string("media_transcribe_unsupported")))
    }

    func testCancelStopsTranscriptionWithoutErrorMessage() async {
        let fake = FakeTranscriber()
        fake.suspendUntilCancelled = true
        let controller = makeController(fake)
        let task = Task { await controller.transcribe(fileURL: url) }
        for _ in 0..<200 where !controller.isTranscribing { try? await Task.sleep(nanoseconds: 5_000_000) }
        XCTAssertTrue(controller.isTranscribing)
        controller.cancel()
        let text = await task.value
        XCTAssertNil(text)
        XCTAssertEqual(controller.phase, .idle)
    }

    // MARK: 合并进输入框

    func testMergerFillsEmptyDraftAndAppendsToExisting() {
        XCTAssertEqual(VoiceTranscriptMerger.merge(draft: "", transcript: " hola "), "hola")
        XCTAssertEqual(VoiceTranscriptMerger.merge(draft: "  ", transcript: "hola"), "hola")
        XCTAssertEqual(VoiceTranscriptMerger.merge(draft: "buenos días  ", transcript: "hola"), "buenos días hola")
        XCTAssertEqual(VoiceTranscriptMerger.merge(draft: "abc", transcript: "  "), "abc")
    }
}

// MARK: - 录音覆盖层：转文字手势与松手路由

@MainActor
private final class TranscribeFakeRecorder: VoiceRecording {
    var durationMs = 3_000
    private(set) var cancelCount = 0
    private(set) var stopCount = 0

    func start() async throws {}

    func stop() throws -> PreparedUploadFile {
        stopCount += 1
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("fake-voice-\(UUID().uuidString).m4a")
        try Data("voice".utf8).write(to: url)
        return PreparedUploadFile(localURL: url, fileName: url.lastPathComponent, contentType: "audio/mp4", size: 5, kind: .audio, durationMilliseconds: durationMs)
    }

    func cancel() { cancelCount += 1 }
}

@MainActor
final class VoiceTranscribeGestureTests: XCTestCase {
    private let cancelFrame = CGRect(x: 20, y: 400, width: 150, height: 60)
    private let transcribeFrame = CGRect(x: 190, y: 400, width: 150, height: 60)

    private func makeRecorder(_ fake: TranscribeFakeRecorder, canTranscribe: Bool) -> VoiceHoldRecorder {
        let recorder = VoiceHoldRecorder(
            recorder: fake, tickInterval: 3_600, permissionStatus: { .granted }, clock: { 100 }
        )
        recorder.canTranscribe = { canTranscribe }
        recorder.cancelFrame = cancelFrame
        recorder.transcribeFrame = transcribeFrame
        return recorder
    }

    private func startRecording(_ recorder: VoiceHoldRecorder) async {
        recorder.press()
        for _ in 0..<200 where recorder.phase != .recording { try? await Task.sleep(nanoseconds: 5_000_000) }
        XCTAssertEqual(recorder.phase, .recording)
    }

    func testResolverPrefersButtonFramesThenFallsBackToUpwardSwipe() {
        func resolve(_ point: CGPoint?, ty: Double, enabled: Bool = true) -> VoiceDragTarget? {
            VoiceDragResolver.target(
                translationY: ty, locationX: point.map { Double($0.x) }, locationY: point.map { Double($0.y) },
                cancelFrame: cancelFrame, transcribeFrame: transcribeFrame, transcribeEnabled: enabled
            )
        }
        XCTAssertEqual(resolve(CGPoint(x: 250, y: 420), ty: -60), .transcribe)
        XCTAssertEqual(resolve(CGPoint(x: 60, y: 420), ty: -60), .cancel)
        XCTAssertNil(resolve(CGPoint(x: 250, y: 700), ty: -10))
        XCTAssertEqual(resolve(CGPoint(x: 250, y: 300), ty: -150), .cancel, "未命中按钮但上滑够远：取消")
        XCTAssertEqual(resolve(CGPoint(x: 250, y: 420), ty: -150, enabled: false), .cancel, "转文字置灰时不会触发转文字")
    }

    func testReleaseOnTranscribeDeliversFileToTranscriberNotToSend() async {
        let fake = TranscribeFakeRecorder()
        let recorder = makeRecorder(fake, canTranscribe: true)
        var sent = false
        var transcribed: PreparedUploadFile?
        recorder.onRecorded = { _ in sent = true }
        recorder.onTranscribeRequested = { transcribed = $0 }
        await startRecording(recorder)
        recorder.dragChanged(translationY: -100, location: CGPoint(x: 250, y: 420))
        XCTAssertEqual(recorder.dragTarget, .transcribe)
        recorder.release()
        XCTAssertFalse(sent, "转文字不自动发送语音")
        XCTAssertEqual(transcribed?.kind, .audio)
        XCTAssertEqual(fake.stopCount, 1)
        XCTAssertEqual(recorder.phase, .idle)
    }

    func testReleaseOnDisabledTranscribeCancelsInsteadOfSending() async {
        let fake = TranscribeFakeRecorder()
        let recorder = makeRecorder(fake, canTranscribe: false)
        var sent = false
        var transcribed = false
        recorder.onRecorded = { _ in sent = true }
        recorder.onTranscribeRequested = { _ in transcribed = true }
        await startRecording(recorder)
        recorder.dragChanged(translationY: -120, location: CGPoint(x: 250, y: 420))
        XCTAssertEqual(recorder.dragTarget, .cancel)
        recorder.release()
        XCTAssertFalse(sent)
        XCTAssertFalse(transcribed)
        XCTAssertEqual(fake.cancelCount, 1)
        XCTAssertEqual(fake.stopCount, 0)
    }

    func testTapTranscribeOnOverlayTranscribes() async {
        let fake = TranscribeFakeRecorder()
        let recorder = makeRecorder(fake, canTranscribe: true)
        var transcribed = false
        recorder.onTranscribeRequested = { _ in transcribed = true }
        await startRecording(recorder)
        recorder.tapTranscribe()
        XCTAssertTrue(transcribed)
    }

    func testTooShortRecordingIsNotTranscribed() async {
        let fake = TranscribeFakeRecorder()
        fake.durationMs = 300
        let recorder = makeRecorder(fake, canTranscribe: true)
        var transcribed = false
        recorder.onTranscribeRequested = { _ in transcribed = true }
        await startRecording(recorder)
        recorder.tapTranscribe()
        XCTAssertFalse(transcribed)
        XCTAssertEqual(recorder.notice, .tooShort)
    }

    func testStateMachineTranscribeReleaseMapsToFinishAndTranscribe() {
        var machine = VoiceRecordingStateMachine()
        _ = machine.press()
        _ = machine.onStarted()
        XCTAssertEqual(machine.release(.transcribe), .finishAndTranscribe)
        XCTAssertEqual(machine.phase, .idle)

        // 录音器尚未启动就松手：任何松手意图都安全取消，不残留。
        var early = VoiceRecordingStateMachine()
        _ = early.press()
        XCTAssertEqual(early.release(.transcribe), .none)
        XCTAssertEqual(early.onStarted(), .cancelRecorder)
    }
}
