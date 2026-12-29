import SwiftUI
import RedCodeNetworking

// 在线状态的 SwiftUI 接入：控制器经 Environment 注入，未注入（旧装配、预览、测试）时各组件不显示、不轮询。

private struct PresenceControllerKey: EnvironmentKey {
    static var defaultValue: PresenceController? { nil }
}

/// 所在 Tab 是否为当前选中 Tab：主界面四个 Tab 常驻、只切透明度，切 Tab 不会触发 onDisappear。
private struct PresenceTabSelectedKey: EnvironmentKey {
    static var defaultValue: Bool { true }
}

public extension EnvironmentValues {
    var presenceController: PresenceController? {
        get { self[PresenceControllerKey.self] }
        set { self[PresenceControllerKey.self] = newValue }
    }

    var presenceTabSelected: Bool {
        get { self[PresenceTabSelectedKey.self] }
        set { self[PresenceTabSelectedKey.self] = newValue }
    }
}

public extension View {
    func presenceController(_ controller: PresenceController?) -> some View {
        environment(\.presenceController, controller)
    }

    /// 私聊页：出现时开始轮询对方在线状态，消失时停止。
    func presenceChatTracking(peerID: String?) -> some View {
        modifier(PresenceChatTrackingModifier(peerID: peerID))
    }

    /// 会话列表 / 联系人页：可见期间批量轮询。
    func presenceListVisibility(_ source: PresenceListSource) -> some View {
        modifier(PresenceListVisibilityModifier(source: source))
    }

    /// 头像右下角在线绿点（带与行背景同色的描边）；离线或无数据不显示。
    func presenceDot(userID: String?, avatarSize: CGFloat, ringColor: Color) -> some View {
        overlay(alignment: .bottomTrailing) {
            PresenceDotView(userID: userID, avatarSize: avatarSize, ringColor: ringColor)
        }
    }
}

/// 页面“可见” = 已出现（未被推入的子页遮住）且所在 Tab 被选中。
private struct PresenceChatTrackingModifier: ViewModifier {
    let peerID: String?
    @Environment(\.presenceController) private var controller
    @Environment(\.presenceTabSelected) private var tabSelected
    @State private var appeared = false

    func body(content: Content) -> some View {
        content
            .onAppear { appeared = true; sync() }
            .onDisappear { appeared = false; sync() }
            .onChange(of: tabSelected) { _ in sync() }
    }

    private func sync() {
        if appeared && tabSelected {
            controller?.enterChat(peerID: peerID)
        } else {
            controller?.leaveChat(peerID: peerID)
        }
    }
}

private struct PresenceListVisibilityModifier: ViewModifier {
    let source: PresenceListSource
    @Environment(\.presenceController) private var controller
    @Environment(\.presenceTabSelected) private var tabSelected
    @State private var appeared = false

    func body(content: Content) -> some View {
        content
            .onAppear { appeared = true; sync() }
            .onDisappear { appeared = false; sync() }
            .onChange(of: tabSelected) { _ in sync() }
    }

    private func sync() {
        controller?.setListVisible(source, visible: appeared && tabSelected)
    }
}

struct PresenceDotView: View {
    let userID: String?
    let avatarSize: CGFloat
    let ringColor: Color
    @Environment(\.presenceController) private var controller

    var body: some View {
        if let controller {
            PresenceDotContent(controller: controller, userID: userID, avatarSize: avatarSize, ringColor: ringColor)
        }
    }
}

private struct PresenceDotContent: View {
    @Environment(\.v4Theme) private var theme
    @ObservedObject var controller: PresenceController
    let userID: String?
    let avatarSize: CGFloat
    let ringColor: Color

    var body: some View {
        if controller.isOnline(userID) {
            let diameter = max(8, (avatarSize * 0.25).rounded())
            ZStack {
                Circle().fill(ringColor)
                Circle()
                    .fill(theme.colors.online)
                    .padding(2)
            }
            .frame(width: diameter, height: diameter)
                .accessibilityLabel(Text(verbatim: RedCodeL10n.string("presence_online")))
                .accessibilityIdentifier("presence-dot")
        }
    }
}
