import SwiftUI

#if canImport(UIKit)
import UIKit
#endif

/// 按住录音按钮（输入栏中替换输入框的“按住录音”条）。
/// 空闲：浅灰圆角条 + “按住录音”；录音中：品牌青胶囊 + 暂停标记 + 波形 + 时长（Android `VoiceRecordingBarContent`）。
public struct VoiceHoldToTalkButton: View {
    @Environment(\.v4Theme) private var theme
    @ObservedObject private var recorder: VoiceHoldRecorder
    @GestureState private var isPressing = false
    /// 同一次触摸只触发一次 press：最大时长自动发送后手指仍按着时，不应重新开始录音。
    @State private var didPress = false
    @State private var pressToken = 0
    @Environment(\.redCodeMetrics) private var metrics

    public init(recorder: VoiceHoldRecorder) {
        _recorder = ObservedObject(wrappedValue: recorder)
    }

    public var body: some View {
        ZStack {
            if recorder.phase == .recording {
                Capsule().fill(theme.accent.accent)
                VoiceRecordingBarContent(elapsedSeconds: recorder.elapsedSeconds)
            } else {
                RoundedRectangle(cornerRadius: 12, style: .continuous).fill(theme.surfaces.field)
                Text(verbatim: RedCodeL10n.string("hold_to_record"))
                    .font(theme.font(.sm, weight: .medium))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                    .padding(.horizontal, 8)
            }
        }
        .frame(maxWidth: .infinity)
        .frame(height: metrics.sizing.composerHeight)
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0, coordinateSpace: .global)
                .updating($isPressing) { _, state, _ in state = true }
                .onChanged { value in
                    if !didPress {
                        didPress = true
                        recorder.press()
                    }
                    recorder.dragChanged(translationY: Double(value.translation.height), location: value.location)
                }
                .onEnded { _ in
                    didPress = false
                    recorder.release()
                }
        )
        .onChange(of: isPressing) { pressing in
            // 手势被系统打断（来电、权限弹窗）时不会收到 onEnded：用单调 token 替代在 asyncAfter 闭包内读取 @GestureState。
            if pressing {
                pressToken += 1
                return
            }
            didPress = false
            let token = pressToken
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) {
                if token == pressToken, recorder.isActive, recorder.phase != .idle { recorder.cancel() }
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string(recorder.phase == .recording ? "recording_release_to_send" : "hold_to_record")))
        .accessibilityAddTraits(.isButton)
    }
}

/// 绿色录音胶囊内部：暂停标记圆 + 白色波形 + 时长。
public struct VoiceRecordingBarContent: View {
    @Environment(\.v4Theme) private var theme
    let elapsedSeconds: Int

    public init(elapsedSeconds: Int) {
        self.elapsedSeconds = elapsedSeconds
    }

    public var body: some View {
        HStack(spacing: 10) {
            ZStack {
                Circle().fill(Color.white)
                HStack(spacing: 3) {
                    ForEach(0..<2, id: \.self) { _ in
                        RoundedRectangle(cornerRadius: 1).fill(theme.accent.accent).frame(width: 3, height: 9)
                    }
                }
            }
            .frame(width: 24, height: 24)
            VoiceBarWaveform()
            Text(verbatim: formatVoiceBarDuration(totalSeconds: elapsedSeconds))
                .font(theme.font(.xs, weight: .medium))
                .foregroundColor(.white)
                .monospacedDigit()
        }
        .padding(.horizontal, 12)
    }
}

private struct VoiceBarWaveform: View {
    @State private var phase = false
    private let barCount = 18

    var body: some View {
        HStack(spacing: 3) {
            ForEach(0..<barCount, id: \.self) { index in
                RoundedRectangle(cornerRadius: 1)
                    .fill(Color.white)
                    .frame(width: 2, height: phase ? 4 + CGFloat((index * 7) % 5 + 1) * 3.2 : 4 + CGFloat((index * 3) % 5 + 1) * 3.2)
                    .animation(
                        .linear(duration: 0.42 + Double(index % 5) * 0.07).repeatForever(autoreverses: true),
                        value: phase
                    )
            }
        }
        .frame(maxWidth: .infinity, maxHeight: 24, alignment: .leading)
        .onAppear { phase = true }
    }
}

private struct GlobalFrameKey: PreferenceKey {
    static let defaultValue: CGRect = .zero
    static func reduce(value: inout CGRect, nextValue: () -> CGRect) { value = nextValue() }
}

private extension View {
    /// 上报视图在 global 坐标系的 frame，用于拖拽命中判定。
    func reportGlobalFrame(_ report: @escaping (CGRect) -> Void) -> some View {
        background(
            GeometryReader { proxy in
                Color.clear.preference(key: GlobalFrameKey.self, value: proxy.frame(in: .global))
            }
        )
        .onPreferenceChange(GlobalFrameKey.self) { report($0) }
    }
}

/// 极短按 / 权限拒绝 / 失败提示的统一承接：轻提示 + 权限拒绝时的 v4 权限引导页。
public struct VoiceRecordingNoticeModifier: ViewModifier {
    @ObservedObject var recorder: VoiceHoldRecorder
    @State private var toast: String?
    @State private var showPermissionGuide = false

    public func body(content: Content) -> some View {
        content
            .v4Toast($toast)
            // v4 权限引导页（011 T031）：麦克风被拒后“去系统设置” / “稍后”。
            .v4PermissionGuide(.microphone, isPresented: $showPermissionGuide, onDismiss: { recorder.clearNotice() })
            .onChange(of: recorder.notice) { notice in
                guard let notice else { return }
                switch notice {
                case .tooShort:
                    toast = RedCodeL10n.string("voice_too_short")
                    recorder.clearNotice()
                case .holdHint:
                    toast = RedCodeL10n.string("hold_to_record")
                    recorder.clearNotice()
                case .permissionDenied:
                    showPermissionGuide = true
                case .failure(let message):
                    toast = message
                    recorder.clearNotice()
                }
            }
    }
}

public extension View {
    /// 接管录音提示：极短按轻提示、失败提示、麦克风权限拒绝的“去设置”引导。
    func voiceRecordingNotices(_ recorder: VoiceHoldRecorder) -> some View {
        modifier(VoiceRecordingNoticeModifier(recorder: recorder))
    }
}
