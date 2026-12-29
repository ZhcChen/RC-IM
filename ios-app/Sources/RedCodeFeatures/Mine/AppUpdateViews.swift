import SwiftUI
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#endif

/// 在应用最外层挂载更新体验（v4，011 T031；对照 Android `UpdateHost`）：启动与回前台时检查；
/// - 可选更新：居中玻璃弹窗（原型 `update/optional`），“稍后”按构建号记住，本次运行不再打扰；
/// - 强制更新（`mandatory`，或任一接口 / WebSocket 返回 426 / 42601）：底层模糊 + 遮罩 + 底部阻断卡片
///   （原型 `update`），盖住登录页与主界面，不可关闭，只能去更新或重新检查。
private struct AppUpdateHostModifier: ViewModifier {
    @ObservedObject var controller: AppUpdateController
    @Environment(\.scenePhase) private var scenePhase
    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        let gate = controller.gate
        ZStack {
            content
                // 强制更新时底层内容不可交互、不可被辅助功能读取，并按原型模糊。
                .blur(radius: gate.isForced ? 3 : 0)
                .allowsHitTesting(!gate.isForced)
                .accessibilityHidden(gate.isForced)
            ZStack {
                switch gate {
                case .none:
                    EmptyView()
                case .optional(let info):
                    V4CenteredOverlay(dimTap: nil) {
                        V4OptionalUpdateDialog(
                            info: info,
                            hasLink: controller.updateURL != nil,
                            showsAppStoreHint: controller.needsAppStoreHint,
                            onLater: { controller.dismiss() },
                            onUpdate: { controller.openOrRecheck() }
                        )
                    }
                    .zIndex(9)
                case .forced(let info, _):
                    ZStack(alignment: .bottom) {
                        theme.colors.overlay.ignoresSafeArea()
                        V4ForcedUpdateCard(
                            info: info,
                            currentVersion: controller.currentVersionName,
                            hasLink: controller.updateURL != nil,
                            showsAppStoreHint: controller.needsAppStoreHint,
                            onUpdate: { controller.openOrRecheck() }
                        )
                    }
                    .transition(.opacity)
                    .zIndex(10)
                }
            }
            .animation(V4Motion.standard, value: gate)
        }
        .task { await controller.checkIfDue() }
        .onChange(of: scenePhase) { phase in
            if phase == .active { Task { await controller.checkIfDue() } }
        }
    }
}

public extension View {
    func redCodeUpdateHost(_ controller: AppUpdateController) -> some View {
        modifier(AppUpdateHostModifier(controller: controller))
    }
}

extension AppUpdateController {
    /// 有链接就跳转更新页，没有（解析失败）就重新检查。
    @MainActor func openOrRecheck() {
        if let url = updateURL {
            AppUpdateURLOpener.open(url)
        } else {
            Task { await check() }
        }
    }
}

enum AppUpdateURLOpener {
    @MainActor static func open(_ url: URL) {
        #if canImport(UIKit)
        UIApplication.shared.open(url)
        #endif
    }
}
