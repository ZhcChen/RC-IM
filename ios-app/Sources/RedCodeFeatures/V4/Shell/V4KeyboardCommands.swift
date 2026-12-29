import SwiftUI
import RedCodeNetworking

// 021 FR-020：外接键盘快捷键。⌘F 搜索、⌘N 新建聊天（外壳级），Esc 关闭面板 / 弹层（各浮层自己挂）。
// 用不可见按钮 + `keyboardShortcut` 注册（iOS 14+），按住 ⌘ 时系统快捷键面板里显示按钮标题。

/// 外壳级快捷键定义（单一来源，便于单测核对键位）。
enum V4ShellShortcut: CaseIterable {
    case search, newChat, escape

    var key: KeyEquivalent {
        switch self {
        case .search: return "f"
        case .newChat: return "n"
        case .escape: return .escape
        }
    }

    var modifiers: EventModifiers { self == .escape ? [] : .command }

    var titleKey: String {
        switch self {
        case .search: return "chat_search"
        case .newChat: return "v4_menu_new_chat"
        case .escape: return "cancel"
        }
    }
}

private struct V4SearchRequestKey: EnvironmentKey {
    static let defaultValue = 0
}

public extension EnvironmentValues {
    /// ⌘F 计数：每按一次加一，会话列表页看到变化就打开全局搜索。
    var v4SearchRequest: Int {
        get { self[V4SearchRequestKey.self] }
        set { self[V4SearchRequestKey.self] = newValue }
    }
}

/// Esc 关闭的登记处（外壳根部持有）。
///
/// 快捷键只沿第一响应者链查找；导航栈里推入的页面（如右栏聊天页）不在根部的响应链上，
/// 挂在那里的 Esc 按钮收不到（模拟器实测：⌘F/⌘N 在根部可用，聊天页里的 Esc 不触发）。
/// 所以各浮层显示时把“关闭”登记到这里，由根部唯一的 Esc 按钮关闭最后登记（最上层）的那个。
@MainActor
public final class V4EscapeCenter: ObservableObject {
    private struct Entry {
        let id: UUID
        let close: () -> Void
    }

    @Published private var entries: [Entry] = []

    public init() {}

    var isActive: Bool { !entries.isEmpty }

    func register(_ id: UUID, close: @escaping () -> Void) {
        entries.removeAll { $0.id == id }
        entries.append(Entry(id: id, close: close))
    }

    func unregister(_ id: UUID) {
        entries.removeAll { $0.id == id }
    }

    /// 关闭最上层浮层；没有登记时返回 false。
    @discardableResult
    func closeTopmost() -> Bool {
        guard let top = entries.popLast() else { return false }
        top.close()
        return true
    }
}

private struct V4EscapeCenterKey: EnvironmentKey {
    static let defaultValue: V4EscapeCenter? = nil
}

public extension EnvironmentValues {
    var v4EscapeCenter: V4EscapeCenter? {
        get { self[V4EscapeCenterKey.self] }
        set { self[V4EscapeCenterKey.self] = newValue }
    }
}

public extension View {
    /// 外壳级快捷键：⌘F 搜索、⌘N 新建聊天、Esc 关闭最上层浮层（需传入外壳的 `V4EscapeCenter`，并注入环境）。
    func v4ShellKeyboardCommands(
        escape: V4EscapeCenter,
        search: @escaping () -> Void,
        newChat: @escaping () -> Void
    ) -> some View {
        background(
            ZStack {
                V4HiddenShortcutButton(shortcut: .search, action: search)
                V4HiddenShortcutButton(shortcut: .newChat, action: newChat)
                V4EscapeRootButton(center: escape)
            }
        )
        .environment(\.v4EscapeCenter, escape)
    }

    /// 浮层显示时 Esc 关闭：有外壳登记处时登记到根部，否则（预览、macOS 等）就地挂 Esc 按钮。
    func v4EscapeCloses(_ isPresented: Bool, close: @escaping () -> Void) -> some View {
        modifier(V4EscapeClosesModifier(isPresented: isPresented, close: close))
    }
}

private struct V4EscapeRootButton: View {
    @ObservedObject var center: V4EscapeCenter

    var body: some View {
        if center.isActive {
            V4HiddenShortcutButton(shortcut: .escape) {
                center.closeTopmost()
            }
        }
    }
}

private struct V4EscapeClosesModifier: ViewModifier {
    let isPresented: Bool
    let close: () -> Void
    @Environment(\.v4EscapeCenter) private var center
    @State private var id = UUID()

    func body(content: Content) -> some View {
        if let center {
            content
                .onAppear { sync(center) }
                .onChange(of: isPresented) { _ in sync(center) }
                .onDisappear { center.unregister(id) }
        } else {
            content.background(
                Group {
                    if isPresented {
                        V4HiddenShortcutButton(shortcut: .escape, action: close)
                    }
                }
            )
        }
    }

    private func sync(_ center: V4EscapeCenter) {
        if isPresented {
            center.register(id, close: close)
        } else {
            center.unregister(id)
        }
    }
}

private struct V4HiddenShortcutButton: View {
    let shortcut: V4ShellShortcut
    let action: () -> Void

    var body: some View {
        Button(RedCodeL10n.string(shortcut.titleKey), action: action)
            .keyboardShortcut(shortcut.key, modifiers: shortcut.modifiers)
            .opacity(0)
            .frame(width: 0, height: 0)
            .allowsHitTesting(false)
            .accessibilityHidden(true)
    }
}
