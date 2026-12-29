import Foundation
import CoreGraphics
import Combine
import RedCodeStorage

/// 录音过程中需要提示用户的事件。
public enum VoiceRecordingNotice: Equatable, Sendable {
    /// 极短按：录音被丢弃。
    case tooShort
    /// 轻点（录音还没开始就松手）：提示要按住。
    case holdHint
    /// 麦克风权限被拒绝：引导去系统设置。
    case permissionDenied
    case failure(String)
}

/// “按住录音”协调器：状态机 + 录音器 + 计时 + 极短按/权限拒绝提示。
/// 手势层（`VoiceHoldToTalkButton`）只调用 `press / dragChanged / release / cancel`；
/// 返回键、切后台、页面消失调用 `cancel()`。
@MainActor
public final class VoiceHoldRecorder: ObservableObject {
    @Published public private(set) var phase: VoiceRecordingPhase = .idle
    @Published public private(set) var dragTarget: VoiceDragTarget?
    @Published public private(set) var startedAt: TimeInterval?
    @Published public private(set) var elapsedSeconds = 0
    @Published public private(set) var notice: VoiceRecordingNotice?
    /// 录音器启动完成前用户已松手（轻点）。
    private var releasedBeforeStart = false
    /// v4：已锁定（手指可离开，点发送 / 删除结束）。
    @Published public private(set) var isLocked = false

    /// 录音完成且有效（时长达标）时回调；调用方通常直接上传发送。
    public var onRecorded: ((PreparedUploadFile) -> Void)?
    /// 上滑到“转文字”松手且录音有效时回调（不发送语音；调用方负责识别并删除该临时文件）。
    public var onTranscribeRequested: ((PreparedUploadFile) -> Void)?
    /// 当前是否允许转文字（离线识别可用且已授权）；不可用时松手在转文字区域按取消处理。
    public var canTranscribe: @MainActor () -> Bool = { false }
    /// 覆盖层按钮在屏幕（global）坐标系下的位置，由覆盖层上报，用于命中判定。
    public var cancelFrame: CGRect?
    public var transcribeFrame: CGRect?
    /// v4 覆盖层“锁定”目标的位置。
    public var lockFrame: CGRect?

    private var machine: VoiceRecordingStateMachine
    private let recorder: any VoiceRecording
    private let clock: () -> TimeInterval
    private let permissionStatus: () -> MicrophonePermissionStatus
    private let tickInterval: TimeInterval
    private var startTask: Task<Void, Never>?
    private var tickTask: Task<Void, Never>?

    public init(
        recorder: any VoiceRecording,
        maxDurationMs: Int = VoiceRecordingStateMachine.defaultMaxDurationMs,
        tickInterval: TimeInterval = 0.2,
        permissionStatus: @escaping () -> MicrophonePermissionStatus = { MicrophonePermission.status() },
        clock: @escaping () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }
    ) {
        self.recorder = recorder
        self.machine = VoiceRecordingStateMachine(maxDurationMs: maxDurationMs)
        self.tickInterval = tickInterval
        self.permissionStatus = permissionStatus
        self.clock = clock
    }

    public var isActive: Bool { machine.isActive }
    public var isRecording: Bool { phase == .recording }

    // MARK: - 手势入口

    public func press() {
        // 权限已被明确拒绝：不进入录音，直接给出去设置的引导。
        if permissionStatus() == .denied {
            notice = .permissionDenied
            return
        }
        guard machine.press() == .startRecorder else { return }
        releasedBeforeStart = false
        notice = nil
        dragTarget = nil
        phase = machine.phase
        startTask = Task { [weak self] in
            guard let self else { return }
            do {
                try await self.recorder.start()
                self.handleStarted()
            } catch {
                self.handleStartFailed(error)
            }
        }
    }

    public func dragChanged(translationY: Double, location: CGPoint? = nil) {
        guard machine.isActive, !isLocked else { return }
        let target = VoiceDragResolver.target(
            translationY: translationY,
            locationX: location.map { Double($0.x) },
            locationY: location.map { Double($0.y) },
            cancelFrame: cancelFrame,
            transcribeFrame: transcribeFrame,
            transcribeEnabled: canTranscribe(),
            lockFrame: phase == .recording ? lockFrame : nil
        )
        if target == .lock {
            lock()
            return
        }
        if target != dragTarget { dragTarget = target }
    }

    /// 进入锁定（只在真正录音中生效）：之后的松手不再发送。
    public func lock() {
        guard phase == .recording, !isLocked else { return }
        isLocked = true
        dragTarget = nil
    }

    /// 锁定状态下点“发送”。
    public func sendLocked() {
        guard isLocked else { return }
        isLocked = false
        apply(machine.release(.send))
    }

    /// 手指抬起：落在“取消发送”上则取消，否则发送；已锁定时忽略（继续录音）。
    public func release() {
        guard !isLocked else { return }
        let action: VoiceReleaseAction
        switch dragTarget {
        case .cancel: action = .cancel
        case .transcribe: action = canTranscribe() ? .transcribe : .cancel
        case .lock, nil: action = .send
        }
        // 轻点一下（录音器还没启动就松手）：稍后给“按住录音”的提示，而不是毫无反应。
        if startTask != nil, action == .send { releasedBeforeStart = true }
        apply(machine.release(action))
    }

    /// 覆盖层上点击“转文字”（用另一根手指或手势结束后）。
    public func tapTranscribe() {
        apply(machine.release(canTranscribe() ? .transcribe : .cancel))
    }

    /// 覆盖层上点击“取消发送”。
    public func tapCancel() {
        apply(machine.release(.cancel))
    }

    /// 返回 / 切后台 / 手势被系统取消 / 离开页面。
    public func cancel() {
        apply(machine.cancel())
    }

    public func clearNotice() {
        notice = nil
    }

    /// 计时一次；超过最大时长自动发送。公开给单测直接驱动。
    public func tick() {
        guard let startedAt else { return }
        let elapsed = max(0, clock() - startedAt)
        elapsedSeconds = Int(elapsed)
        apply(machine.onTick(elapsedMs: Int(elapsed * 1_000)))
    }

    // MARK: - 内部

    private func handleStarted() {
        startTask = nil
        switch machine.onStarted() {
        case .cancelRecorder:
            recorder.cancel()
            resetUI()
            if releasedBeforeStart {
                releasedBeforeStart = false
                notice = .holdHint
            }
        default:
            phase = machine.phase
            startedAt = clock()
            elapsedSeconds = 0
            startTicker()
        }
    }

    private func handleStartFailed(_ error: Error) {
        startTask = nil
        machine.onStartFailed()
        resetUI()
        if error is CancellationError { return }
        if let voice = error as? VoiceMediaError, voice == .microphonePermissionDenied {
            notice = .permissionDenied
        } else {
            notice = .failure(RedCodeUserText.message(for: error))
        }
    }

    private func apply(_ command: VoiceRecordingCommand) {
        switch command {
        case .none, .startRecorder:
            phase = machine.phase
        case .cancelRecorder:
            recorder.cancel()
            resetUI()
        case .finishAndSend:
            finishAndDeliver(transcribe: false)
        case .finishAndTranscribe:
            finishAndDeliver(transcribe: true)
        }
    }

    private func finishAndDeliver(transcribe: Bool) {
        resetUI()
        do {
            let file = try recorder.stop()
            switch VoiceRecordingPolicy.evaluate(durationMs: file.durationMilliseconds) {
            case .accept:
                if transcribe { onTranscribeRequested?(file) } else { onRecorded?(file) }
            case .tooShort:
                try? FileManager.default.removeItem(at: file.localURL)
                notice = .tooShort
            }
        } catch {
            notice = .failure(RedCodeUserText.message(for: error))
        }
    }

    private func resetUI() {
        tickTask?.cancel()
        tickTask = nil
        phase = machine.phase
        isLocked = false
        dragTarget = nil
        startedAt = nil
        elapsedSeconds = 0
    }

    private func startTicker() {
        tickTask?.cancel()
        let nanos = UInt64(max(0.01, tickInterval) * 1_000_000_000)
        tickTask = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: nanos)
                if Task.isCancelled { return }
                self?.tick()
            }
        }
    }
}
