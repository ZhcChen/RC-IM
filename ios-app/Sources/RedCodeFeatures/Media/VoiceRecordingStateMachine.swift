import Foundation
import CoreGraphics

/// 语音录制阶段：`starting` 表示已按下、录音器尚未真正开始（异步 start 进行中）。
public enum VoiceRecordingPhase: Equatable, Sendable {
    case idle
    case starting
    case recording
}

/// 手指松开时的意图，对应覆盖层的拖拽目标。
/// `transcribe`：用 Apple 设备端离线识别把录音转成文字填入输入框（不发送语音）。
public enum VoiceReleaseAction: Equatable, Sendable {
    case send
    case cancel
    case transcribe
}

/// 状态机要求调用方执行的副作用。
public enum VoiceRecordingCommand: Equatable, Sendable {
    case none
    /// 启动录音器。
    case startRecorder
    /// 丢弃录音（录音器已开始则 cancel 并删除文件）。
    case cancelRecorder
    /// 结束录音并作为语音消息发送。
    case finishAndSend
    /// 结束录音并离线转文字（不发送语音）。
    case finishAndTranscribe
}

/// 按住录音的纯状态机，对应 Android `VoiceRecordingStateMachine`，不依赖 AVFoundation，便于单测。
///
/// 关键竞态：录音器 start 是异步的，用户可能在它真正开始之前就松手/返回/切后台。
/// 此时不能直接取消 start（会让已启动的录音器残留），而是记下 `pendingRelease`，
/// 等 `onStarted()` 回调时立即取消录音器。
///
/// 最大时长策略：达到 `maxDurationMs`（默认 60 秒）时自动结束并发送，手指之后再松开不会重复触发。
public struct VoiceRecordingStateMachine: Equatable, Sendable {
    public static let defaultMaxDurationMs: Int = 60_000

    public let maxDurationMs: Int
    public private(set) var phase: VoiceRecordingPhase = .idle
    private var pendingRelease: VoiceReleaseAction?

    public init(maxDurationMs: Int = VoiceRecordingStateMachine.defaultMaxDurationMs) {
        self.maxDurationMs = maxDurationMs
    }

    public var isActive: Bool { phase != .idle }

    public mutating func press() -> VoiceRecordingCommand {
        guard phase == .idle else { return .none }
        phase = .starting
        pendingRelease = nil
        return .startRecorder
    }

    /// 录音器已真正开始。若期间用户已松手/取消，则立即取消，不残留。
    public mutating func onStarted() -> VoiceRecordingCommand {
        guard phase == .starting else { return .cancelRecorder }
        let pending = pendingRelease
        pendingRelease = nil
        if pending != nil {
            // 还没录到任何有意义的内容就松手：一律安全取消（过短的录音本来也会被丢弃）。
            phase = .idle
            return .cancelRecorder
        }
        phase = .recording
        return .none
    }

    public mutating func onStartFailed() {
        phase = .idle
        pendingRelease = nil
    }

    public mutating func release(_ action: VoiceReleaseAction) -> VoiceRecordingCommand {
        switch phase {
        case .idle:
            return .none
        case .starting:
            pendingRelease = action
            return .none
        case .recording:
            phase = .idle
            switch action {
            case .send: return .finishAndSend
            case .cancel: return .cancelRecorder
            case .transcribe: return .finishAndTranscribe
            }
        }
    }

    /// 返回 / 切后台 / 手势被系统取消 / 离开页面。
    public mutating func cancel() -> VoiceRecordingCommand {
        release(.cancel)
    }

    /// 定时检查；录音中超过最大时长则自动结束并发送。
    public mutating func onTick(elapsedMs: Int) -> VoiceRecordingCommand {
        guard phase == .recording, elapsedMs >= maxDurationMs else { return .none }
        phase = .idle
        return .finishAndSend
    }
}

/// 录音结果裁决：极短按（不足 `minimumDurationMs`）丢弃并提示。
public enum VoiceRecordingVerdict: Equatable, Sendable {
    case accept
    case tooShort
}

public enum VoiceRecordingPolicy {
    public static let minimumDurationMs = 1_000

    public static func evaluate(durationMs: Int?) -> VoiceRecordingVerdict {
        guard let durationMs, durationMs >= minimumDurationMs else { return .tooShort }
        return .accept
    }
}

/// 覆盖层拖拽目标：手指落在“转文字”按钮上进入转文字；落在“取消发送”或上滑超过阈值进入取消。
public enum VoiceDragTarget: Equatable, Sendable {
    case cancel
    case transcribe
    /// v4：拖到“锁定”即进入免按录音（松手不发送，点发送或删除结束）。
    case lock
}

public enum VoiceDragResolver {
    /// 上滑超过该距离（pt）视为落在“取消发送”上。
    public static let cancelThreshold: Double = 80

    /// 按钮区域优先：手指在“转文字”按钮内（且转文字可用）→ 转文字；在“取消发送”按钮内 → 取消；
    /// 否则退回上滑阈值判定。转文字不可用时落在其按钮上不会触发转文字（上滑够远则按取消处理，不会误发语音）。
    public static func target(
        translationY: Double,
        locationX: Double?,
        locationY: Double?,
        cancelFrame: CGRect?,
        transcribeFrame: CGRect?,
        transcribeEnabled: Bool,
        lockFrame: CGRect? = nil
    ) -> VoiceDragTarget? {
        if let locationX, let locationY {
            let point = CGPoint(x: locationX, y: locationY)
            if let lockFrame, lockFrame.contains(point) { return .lock }
            if transcribeEnabled, let transcribeFrame, transcribeFrame.contains(point) { return .transcribe }
            if let cancelFrame, cancelFrame.contains(point) { return .cancel }
        }
        return target(translationY: translationY)
    }

    /// `translationY` 为手势起点到当前位置的垂直位移（向上为负）。
    public static func target(translationY: Double) -> VoiceDragTarget? {
        translationY <= -cancelThreshold ? .cancel : nil
    }
}

/// 录音时长文案 m:ss（对应 Android `formatVoiceBarDuration`）。
public func formatVoiceBarDuration(totalSeconds: Int) -> String {
    let safe = max(0, totalSeconds)
    return "\(safe / 60):" + String(format: "%02d", safe % 60)
}

/// 录音中已用秒数：未开始为 0，时钟回拨不为负（对应 Android `voiceRecordingElapsedSeconds`）。
public func voiceRecordingElapsedSeconds(startedAt: TimeInterval?, now: TimeInterval) -> Int {
    guard let startedAt else { return 0 }
    return max(0, Int(now - startedAt))
}
