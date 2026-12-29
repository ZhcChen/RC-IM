import RedCodeCore
import SwiftUI
#if os(iOS)
import UIKit

// 诊断：iOS 15 上“首页点会话行没反应”时，靠它判断触摸实际落在哪个视图、有没有被取消。
// 只读：识别器只观察触摸，结束或取消时置为 failed；不拦截、不延迟任何触摸，也不改变其它识别器的结果。
// 只记类名与坐标，不记任何内容。日志类别 `touch`，随诊断日志导出。

public extension View {
    /// 在所在窗口上挂一个只读触摸探针（视图离开窗口时摘下）。
    func v4TouchProbe() -> some View {
        background(V4TouchProbeHook().accessibilityHidden(true))
    }
}

private struct V4TouchProbeHook: UIViewRepresentable {
    func makeUIView(context: Context) -> HookView {
        let view = HookView()
        view.isUserInteractionEnabled = false
        return view
    }

    func updateUIView(_ uiView: HookView, context: Context) {}

    final class HookView: UIView {
        private var recognizer: V4TouchProbeRecognizer?

        override func willMove(toWindow newWindow: UIWindow?) {
            super.willMove(toWindow: newWindow)
            if let recognizer, let old = recognizer.view { old.removeGestureRecognizer(recognizer) }
            recognizer = nil
            guard let newWindow else { return }
            let probe = V4TouchProbeRecognizer()
            newWindow.addGestureRecognizer(probe)
            recognizer = probe
        }
    }
}

private final class V4TouchProbeRecognizer: UIGestureRecognizer {
    init() {
        super.init(target: nil, action: nil)
        cancelsTouchesInView = false
        delaysTouchesBegan = false
        delaysTouchesEnded = false
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let touch = touches.first, let window = view else { return }
        let point = touch.location(in: window)
        let hit = window.hitTest(point, with: event)
        var chain: [String] = []
        var node = hit
        while let current = node, chain.count < 9 {
            var name = String(describing: type(of: current))
            if !current.isUserInteractionEnabled { name += "(ui=off)" }
            if current.alpha < 0.05 { name += "(a=0)" }
            chain.append(name)
            node = current.superview
        }
        AppLog.info(
            "touch",
            "begin x=\(Int(point.x)) y=\(Int(point.y)) win=\(Int(window.bounds.width))x\(Int(window.bounds.height)) hit=\(chain.joined(separator: " < "))"
        )
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
        AppLog.info("touch", "end")
        state = .failed
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) {
        AppLog.info("touch", "cancelled")
        state = .failed
    }
}
#else
public extension View {
    func v4TouchProbe() -> some View { self }
}
#endif
