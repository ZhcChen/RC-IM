import SwiftUI

/// 通知权限被拒后的引导（v4，011 T031）：原型 `perm/notify/blocked` 整页引导（底部弹出），
/// “去系统设置”走 `confirmGuide()`（打开系统设置），“稍后”/返回走 `dismissGuide()`；判定与冷却策略不变。
private struct NotificationPromptModifier: ViewModifier {
    @ObservedObject var controller: NotificationPromptController
    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        content
            .task { await controller.evaluateOnce() }
            .sheet(isPresented: Binding(
                get: { controller.guideVisible },
                set: { if !$0 { controller.dismissGuide() } }
            )) {
                if let guide = V4PermissionGuide.make(kind: .notification, state: .denied) {
                    V4PermissionGuidePage(
                        guide: guide,
                        onPrimary: { controller.confirmGuide() },
                        onClose: { controller.dismissGuide() }
                    )
                    .v4Theme(theme)
                }
            }
    }
}

public extension View {
    /// 登录后首次进入主界面：首次直接请求系统通知权限；被拒绝后按冷却策略弹出引导，可跳转系统设置。
    func redCodeNotificationPrompt(_ controller: NotificationPromptController) -> some View {
        modifier(NotificationPromptModifier(controller: controller))
    }
}
