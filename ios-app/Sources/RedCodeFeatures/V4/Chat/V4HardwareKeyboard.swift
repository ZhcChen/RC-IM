import SwiftUI
#if os(iOS)
import GameController
#endif

// 021 FR-020：外接键盘（iPad 妙控键盘等）在聊天输入框里回车发送、Shift+回车换行。
//
// 做法：在输入框文本写入时识别“回车插入了一个换行”。
// - 先试过 SwiftUI `onKeyPress(.return)`：输入框获得焦点时回车由系统输入框先处理，处理器不触发（模拟器实测），放弃。
// - 只在连接了外接键盘时拦截（`GCKeyboard.coalesced`），iPhone / 软键盘回车仍是换行，行为不变。
// - Shift / Option + 回车照常换行。
// - 输入法组字时回车用于上屏，不会插入换行，因此不受影响。
// - 空内容回车不发送，也不插入空行。

/// 输入框文本变化的处理结果（纯逻辑，便于单测）。
public enum V4ReturnKeyAction: Equatable, Sendable {
    /// 正常写入新文本。
    case accept
    /// 撤回这个换行，发送原内容。
    case send
    /// 撤回这个换行，什么也不做（空内容回车）。
    case swallow

    /// - Parameters:
    ///   - old: 变化前文本；new: 变化后文本。
    ///   - hardwareKeyboard: 是否连接外接键盘。
    ///   - newlineModifierHeld: Shift / Option 是否按下。
    ///   - hasAttachments: 待发送区有附件（只有附件、没有文字时回车也发送）。
    public static func resolve(
        old: String,
        new: String,
        hardwareKeyboard: Bool,
        newlineModifierHeld: Bool,
        hasAttachments: Bool = false
    ) -> V4ReturnKeyAction {
        guard hardwareKeyboard, !newlineModifierHeld, isSingleNewlineInsertion(old: old, new: new) else { return .accept }
        if hasAttachments { return .send }
        return old.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? .swallow : .send
    }

    /// `new` 是否恰好是在 `old` 某处插入了一个换行。
    static func isSingleNewlineInsertion(old: String, new: String) -> Bool {
        let oldChars = Array(old), newChars = Array(new)
        guard newChars.count == oldChars.count + 1 else { return false }
        var prefix = 0
        while prefix < oldChars.count, oldChars[prefix] == newChars[prefix] { prefix += 1 }
        guard newChars[prefix] == "\n" else { return false }
        return Array(newChars[(prefix + 1)...]) == Array(oldChars[prefix...])
    }
}

/// 外接键盘状态。
@MainActor
public enum V4HardwareKeyboardState {
    public static var isConnected: Bool {
        #if os(iOS)
        var forced = false
        #if DEBUG
        // XCUITest 在模拟器里拿不到 GCKeyboard（模拟器 GUI 工具未连接硬件键盘），用启动参数声明“视为已连接”。
        forced = ProcessInfo.processInfo.arguments.contains(uiTestingFlag)
        #endif
        return resolveConnected(forcedByUITest: forced, systemKeyboardPresent: GCKeyboard.coalesced != nil)
        #else
        return false
        #endif
    }

    static let uiTestingFlag = "--redcode-ui-testing-hardware-keyboard"

    /// 外接键盘是否视为已连接（纯逻辑，便于单测）：系统报告有键盘，或 DEBUG 下 UI 测试强制声明。
    nonisolated static func resolveConnected(forcedByUITest: Bool, systemKeyboardPresent: Bool) -> Bool {
        forcedByUITest || systemKeyboardPresent
    }

    /// Shift / Option 任一按下（换行修饰键）。
    public static var isNewlineModifierHeld: Bool {
        #if os(iOS)
        guard let input = GCKeyboard.coalesced?.keyboardInput else { return false }
        let codes: [GCKeyCode] = [.leftShift, .rightShift, .leftAlt, .rightAlt]
        return codes.contains { input.button(forKeyCode: $0)?.isPressed == true }
        #else
        return false
        #endif
    }
}

public extension Binding where Value == String {
    /// 聊天输入框绑定：外接键盘回车发送（见文件头）。
    ///
    /// 拦下的回车不能简单地“不写入”：模型值没变时 SwiftUI 不会把文字推回输入框，换行会留在界面上与草稿不一致。
    /// 所以先照常写入，下一轮主循环再改回原值（输入框随之同步），然后发送。
    @MainActor
    func v4HardwareReturnSends(
        hasAttachments: @escaping @MainActor () -> Bool = { false },
        _ send: @escaping @MainActor () -> Void
    ) -> Binding<String> {
        Binding(
            get: { wrappedValue },
            set: { newValue in
                let old = wrappedValue
                let action = V4ReturnKeyAction.resolve(
                    old: old,
                    new: newValue,
                    hardwareKeyboard: V4HardwareKeyboardState.isConnected,
                    newlineModifierHeld: V4HardwareKeyboardState.isNewlineModifierHeld,
                    hasAttachments: hasAttachments()
                )
                wrappedValue = newValue
                guard action != .accept else { return }
                DispatchQueue.main.async {
                    if wrappedValue == newValue { wrappedValue = old }
                    if action == .send { send() }
                }
            }
        )
    }
}
