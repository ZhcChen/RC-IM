import AVFoundation
import Foundation
import Combine
import RedCodeStorage

/// 录音器抽象：`VoiceRecorderController` 是 AVAudioRecorder 实现，单测用假实现。
@MainActor
public protocol VoiceRecording: AnyObject {
    func start() async throws
    func stop() throws -> PreparedUploadFile
    func cancel()
}

/// 麦克风权限状态（与 AVAudioSession 解耦，便于单测与权限拒绝引导）。
public enum MicrophonePermissionStatus: Equatable, Sendable {
    case granted
    case denied
    case undetermined
}

public enum MicrophonePermission {
    public static func status() -> MicrophonePermissionStatus {
        #if os(iOS)
        switch AVAudioSession.sharedInstance().recordPermission {
        case .granted: return .granted
        case .denied: return .denied
        case .undetermined: return .undetermined
        @unknown default: return .undetermined
        }
        #else
        return status(for: AVCaptureDevice.authorizationStatus(for: .audio))
        #endif
    }

    /// macOS 麦克风授权映射（AVCaptureDevice）；`restricted`（家长控制/MDM）按拒绝处理，引导去系统设置。
    public static func status(for authorization: AVAuthorizationStatus) -> MicrophonePermissionStatus {
        switch authorization {
        case .authorized: return .granted
        case .denied, .restricted: return .denied
        case .notDetermined: return .undetermined
        @unknown default: return .undetermined
        }
    }
}

@MainActor
public final class VoiceRecorderController: ObservableObject, VoiceRecording {
    @Published public private(set) var isRecording = false
    @Published public private(set) var errorMessage: String?

    private var recorder: AVAudioRecorder?
    private var startedAt: Date?
    private var currentURL: URL?

    public init() {}

    public func start() async throws {
        #if os(iOS)
        let granted = await requestRecordPermission()
        guard granted else {
            throw VoiceMediaError.microphonePermissionDenied
        }
        let session = AVAudioSession.sharedInstance()
        try session.setCategory(.playAndRecord, mode: .spokenAudio, options: [.defaultToSpeaker])
        try session.setActive(true)
        #else
        // macOS 无 AVAudioSession；未决定时弹系统授权框，已拒绝/受限时直接报权限错误。
        let granted: Bool
        switch AVCaptureDevice.authorizationStatus(for: .audio) {
        case .authorized: granted = true
        case .notDetermined: granted = await AVCaptureDevice.requestAccess(for: .audio)
        default: granted = false
        }
        guard granted else {
            throw VoiceMediaError.microphonePermissionDenied
        }
        #endif

        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("voice-\(UUID().uuidString)")
            .appendingPathExtension("m4a")
        let settings: [String: Any] = [
            AVFormatIDKey: Int(kAudioFormatMPEG4AAC),
            AVSampleRateKey: 44_100,
            AVNumberOfChannelsKey: 1,
            AVEncoderAudioQualityKey: AVAudioQuality.high.rawValue,
        ]
        let recorder = try AVAudioRecorder(url: url, settings: settings)
        recorder.prepareToRecord()
        guard recorder.record() else {
            throw VoiceMediaError.recordingFailed
        }
        self.recorder = recorder
        self.currentURL = url
        self.startedAt = Date()
        self.errorMessage = nil
        self.isRecording = true
    }

    public func stop() throws -> PreparedUploadFile {
        guard let recorder, let currentURL else {
            throw VoiceMediaError.notRecording
        }
        recorder.stop()
        self.recorder = nil
        self.currentURL = nil
        self.isRecording = false
        deactivateSession()

        let duration = startedAt.map { max(0, Int(Date().timeIntervalSince($0) * 1_000)) }
        startedAt = nil
        let size = (try? FileManager.default.attributesOfItem(atPath: currentURL.path)[.size] as? NSNumber)?.int64Value ?? 0
        guard size > 0 else {
            try? FileManager.default.removeItem(at: currentURL)
            throw VoiceMediaError.emptyRecording
        }
        return try MediaUploadPreparer.prepareFile(
            at: currentURL,
            kind: .audio,
            fileName: currentURL.lastPathComponent,
            contentType: "audio/mp4",
            durationMilliseconds: duration
        )
    }

    public func cancel() {
        recorder?.stop()
        recorder = nil
        isRecording = false
        startedAt = nil
        if let currentURL {
            try? FileManager.default.removeItem(at: currentURL)
        }
        currentURL = nil
        deactivateSession()
    }

    private func deactivateSession() {
        #if os(iOS)
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
        #endif
    }

    #if os(iOS)
    private func requestRecordPermission() async -> Bool {
        await withCheckedContinuation { continuation in
            AVAudioSession.sharedInstance().requestRecordPermission { granted in
                continuation.resume(returning: granted)
            }
        }
    }
    #endif
}

/// 语音消息播放：同一时刻只播一条（开始新的会停掉上一条）；点播放键在 播放 / 暂停 / 续播 之间切换；
/// 播完自动回到开头（按钮复位、进度归零）；播放中按 30Hz 更新 `progress`（0...1）供波形着色。
@MainActor
public final class VoicePlaybackController: NSObject, ObservableObject, AVAudioPlayerDelegate {
    @Published public private(set) var isPlaying = false
    /// 播放进度 0...1；暂停时停在当前位置，播完或停止后归零。
    @Published public private(set) var progress: Double = 0
    @Published public private(set) var errorMessage: String?

    private var player: AVAudioPlayer?
    private var playingURL: URL?
    private var ticker: Timer?

    /// 当前正在播放的那一条（全局唯一）。
    private static weak var current: VoicePlaybackController?

    public override init() { super.init() }

    /// 点播放键：播放中 → 暂停；暂停中 → 续播；否则从头播放。
    public func play(url: URL) throws {
        if isPlaying {
            pause()
            return
        }
        if let player, playingURL == url {
            try resume(player)
            return
        }
        Self.current?.stop()
        #if canImport(UIKit)
        // 播放类别：静音开关打开时语音消息也要出声（同聊天类 App）。
        try? AVAudioSession.sharedInstance().setCategory(.playback, mode: .default)
        try? AVAudioSession.sharedInstance().setActive(true)
        #endif
        let player = try AVAudioPlayer(contentsOf: url)
        player.delegate = self
        player.prepareToPlay()
        try resume(player)
        self.playingURL = url
    }

    private func resume(_ player: AVAudioPlayer) throws {
        guard player.play() else {
            throw VoiceMediaError.playbackFailed
        }
        self.player = player
        errorMessage = nil
        isPlaying = true
        Self.current = self
        startTicker()
    }

    public func pause() {
        player?.pause()
        isPlaying = false
        stopTicker()
        updateProgress()
    }

    public func stop() {
        player?.stop()
        player = nil
        playingURL = nil
        isPlaying = false
        progress = 0
        stopTicker()
        if Self.current === self { Self.current = nil }
    }

    nonisolated public func audioPlayerDidFinishPlaying(_ player: AVAudioPlayer, successfully flag: Bool) {
        Task { @MainActor in self.stop() }
    }

    private func startTicker() {
        stopTicker()
        let timer = Timer(timeInterval: 1.0 / 30.0, repeats: true) { [weak self] timer in
            guard let self else { timer.invalidate(); return }
            Task { @MainActor in self.updateProgress() }
        }
        RunLoop.main.add(timer, forMode: .common)
        ticker = timer
    }

    private func stopTicker() {
        ticker?.invalidate()
        ticker = nil
    }

    private func updateProgress() {
        guard let player, player.duration > 0 else { return }
        progress = min(1, max(0, player.currentTime / player.duration))
    }
}

public enum VoiceMediaError: LocalizedError, Equatable, Sendable {
    case microphonePermissionDenied
    case recordingFailed
    case emptyRecording
    case notRecording
    case playbackFailed

    public var errorDescription: String? {
        switch self {
        case .microphonePermissionDenied:
            RedCodeL10n.string("media_mic_permission_denied")
        case .recordingFailed:
            RedCodeL10n.string("voice_record_start_failed")
        case .emptyRecording:
            RedCodeL10n.string("voice_record_file_empty")
        case .notRecording:
            RedCodeL10n.string("voice_record_failed")
        case .playbackFailed:
            RedCodeL10n.string("media_voice_playback_failed")
        }
    }
}
