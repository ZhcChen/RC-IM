import XCTest
@testable import RedCodeFeatures

/// 021 FR-020：外接键盘回车判定。
final class V4ReturnKeyActionTests: XCTestCase {
    private func resolve(_ old: String, _ new: String, keyboard: Bool = true, modifier: Bool = false) -> V4ReturnKeyAction {
        V4ReturnKeyAction.resolve(old: old, new: new, hardwareKeyboard: keyboard, newlineModifierHeld: modifier)
    }

    func testReturnWithHardwareKeyboardSends() {
        XCTAssertEqual(resolve("hola", "hola\n"), .send)
        XCTAssertEqual(resolve("hola mundo", "hola\n mundo"), .send, "光标在中间按回车也发送")
    }

    func testShiftOrOptionKeepsNewline() {
        XCTAssertEqual(resolve("hola", "hola\n", modifier: true), .accept)
    }

    func testNoHardwareKeyboardKeepsNewline() {
        XCTAssertEqual(resolve("hola", "hola\n", keyboard: false), .accept, "iPhone 软键盘回车仍换行")
    }

    func testEmptyReturnIsSwallowed() {
        XCTAssertEqual(resolve("", "\n"), .swallow)
        XCTAssertEqual(resolve("  ", "  \n"), .swallow)
    }

    func testOrdinaryEditsAndPastesAreAccepted() {
        XCTAssertEqual(resolve("hol", "hola"), .accept)
        XCTAssertEqual(resolve("a", "a\nb"), .accept, "粘贴多行不是回车")
        XCTAssertEqual(resolve("ni", "你"), .accept, "输入法上屏")
        XCTAssertEqual(resolve("hola\n", "hola"), .accept, "删除")
    }

    func testReturnWithOnlyAttachmentsSends() {
        XCTAssertEqual(
            V4ReturnKeyAction.resolve(old: "", new: "\n", hardwareKeyboard: true, newlineModifierHeld: false, hasAttachments: true),
            .send,
            "只有附件、没有文字时回车也发送"
        )
    }

    func testHardwareKeyboardConnectedDecision() {
        XCTAssertFalse(V4HardwareKeyboardState.resolveConnected(forcedByUITest: false, systemKeyboardPresent: false))
        XCTAssertTrue(V4HardwareKeyboardState.resolveConnected(forcedByUITest: false, systemKeyboardPresent: true))
        XCTAssertTrue(V4HardwareKeyboardState.resolveConnected(forcedByUITest: true, systemKeyboardPresent: false))
    }

    func testShellShortcutKeys() {
        XCTAssertEqual(V4ShellShortcut.search.key, "f")
        XCTAssertEqual(V4ShellShortcut.search.modifiers, .command)
        XCTAssertEqual(V4ShellShortcut.newChat.key, "n")
        XCTAssertEqual(V4ShellShortcut.newChat.modifiers, .command)
        XCTAssertEqual(V4ShellShortcut.escape.key, .escape)
        XCTAssertTrue(V4ShellShortcut.escape.modifiers.isEmpty)
        let combos = V4ShellShortcut.allCases.map { "\($0.key.character)-\($0.modifiers.rawValue)" }
        XCTAssertEqual(Set(combos).count, combos.count, "键位不冲突")
    }
}
