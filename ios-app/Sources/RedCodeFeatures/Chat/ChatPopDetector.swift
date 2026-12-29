import SwiftUI

#if canImport(UIKit)
import UIKit

/// 页面真正被弹出（返回 / 右滑返回 / 被移出层级）时回调；在它上面推入子页面（用户详情、聊天信息等）不触发。
/// SwiftUI 的 `onDisappear` 分不清“被推走盖住”和“被弹出”，聊天页若在 `onDisappear` 里清空消息，
/// 从用户详情返回就得整页重新加载并重新滚动。
private struct V4PopDetector: UIViewControllerRepresentable {
    let onPop: () -> Void

    func makeUIViewController(context: Context) -> Probe {
        let probe = Probe()
        probe.onPop = onPop
        return probe
    }

    func updateUIViewController(_ controller: Probe, context: Context) {
        controller.onPop = onPop
    }

    static func dismantleUIViewController(_ controller: Probe, coordinator: ()) {
        // 视图从层级里被移除（如分栏右栏关闭、Tab 内容被换掉）：同样算离开。
        // 此时 SwiftUI 正在销毁视图图，同步回调里改状态会崩（独占访问检查），推迟到下一个 runloop 并只触发一次。
        DispatchQueue.main.async { controller.fire() }
    }

    final class Probe: UIViewController {
        var onPop: (() -> Void)?
        private var fired = false

        func fire() {
            guard !fired else { return }
            fired = true
            onPop?()
        }

        override func viewDidDisappear(_ animated: Bool) {
            super.viewDidDisappear(animated)
            guard let nav = navigationController else {
                fire()
                return
            }
            // 找到本页在导航栈里的直接子控制器；它还在栈里就是被盖住，不在了就是被弹出。
            var host: UIViewController? = self
            while let current = host, current.parent !== nav { host = current.parent }
            if let host, nav.viewControllers.contains(host) { return }
            fire()
        }
    }
}

extension View {
    func v4OnPop(perform action: @escaping () -> Void) -> some View {
        background(V4PopDetector(onPop: action).frame(width: 0, height: 0).allowsHitTesting(false))
    }
}
#else
extension View {
    func v4OnPop(perform action: @escaping () -> Void) -> some View { self }
}
#endif
