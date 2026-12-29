import Foundation
#if os(iOS)
import GameController
#endif

/// D13：@ 候选显示期间，监听 iPad 外接键盘的上 / 下方向键移动选中行（回车、Esc 另走输入框与 `v4EscapeCloses`）。
///
/// 与 `V4HardwareKeyboard` 同一思路：输入框获得焦点时 SwiftUI 的 `onKeyPress` 不触发，改用 `GCKeyboard` 的按键回调；
/// 回调只观察、不拦截（方向键仍会让输入框光标移动，对单个 `@xxx` 前缀无影响）。没有外接键盘、非 iOS 宿主时什么也不做。
@MainActor
public final class MentionKeyboardObserver {
    private var onMove: (@MainActor (Int) -> Void)?
    #if os(iOS)
    private var connectObserver: NSObjectProtocol?
    #endif

    public init() {}

    /// `onMove`：上键 -1、下键 +1。重复调用会替换回调。
    public func start(onMove: @escaping @MainActor (Int) -> Void) {
        self.onMove = onMove
        #if os(iOS)
        attach()
        if connectObserver == nil {
            connectObserver = NotificationCenter.default.addObserver(
                forName: .GCKeyboardDidConnect, object: nil, queue: .main
            ) { [weak self] _ in
                Task { @MainActor in self?.attach() }
            }
        }
        #endif
    }

    public func stop() {
        onMove = nil
        #if os(iOS)
        if let connectObserver { NotificationCenter.default.removeObserver(connectObserver) }
        connectObserver = nil
        GCKeyboard.coalesced?.keyboardInput?.keyChangedHandler = nil
        #endif
    }

    #if os(iOS)
    private func attach() {
        guard let input = GCKeyboard.coalesced?.keyboardInput else { return }
        input.keyChangedHandler = { [weak self] _, _, keyCode, pressed in
            guard pressed else { return }
            let delta: Int
            switch keyCode {
            case .upArrow: delta = -1
            case .downArrow: delta = 1
            default: return
            }
            Task { @MainActor in self?.onMove?(delta) }
        }
    }
    #endif
}
