import SwiftUI

// MARK: - 底部操作菜单

public struct V4SheetAction: Identifiable {
    public let id = UUID()
    public let title: String
    public let icon: String?
    public let danger: Bool
    public let action: () -> Void

    public init(_ title: String, icon: String? = nil, danger: Bool = false, action: @escaping () -> Void) {
        self.title = title
        self.icon = icon
        self.danger = danger
        self.action = action
    }
}

/// 底部操作菜单面板（原型 `K.sheet` / `.ksheet`）：玻璃分组（圆角 20，可选标题）+ 独立取消按钮；
/// 左右 10、底 28；每项 54 高、--fs-lg 主色（危险项红色），取消 56 高 600。
public struct V4ActionSheetPanel: View {
    let title: String?
    let actions: [V4SheetAction]
    let cancelTitle: String
    let dismiss: () -> Void

    @Environment(\.v4Theme) private var theme

    public init(title: String? = nil, actions: [V4SheetAction], cancelTitle: String, dismiss: @escaping () -> Void) {
        self.title = title
        self.actions = actions
        self.cancelTitle = cancelTitle
        self.dismiss = dismiss
    }

    public var body: some View {
        VStack(spacing: 8) {
            VStack(spacing: 0) {
                if let title {
                    Text(verbatim: title)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .multilineTextAlignment(.center)
                        .frame(maxWidth: .infinity)
                        .padding(EdgeInsets(top: 14, leading: 16, bottom: 10, trailing: 16))
                }
                ForEach(Array(actions.enumerated()), id: \.element.id) { index, item in
                    Button {
                        dismiss()
                        item.action()
                    } label: {
                        HStack(spacing: 10) {
                            if let icon = item.icon { V4Icon(icon, size: .md) }
                            Text(verbatim: item.title)
                        }
                        .font(theme.font(.lg))
                        .foregroundColor(item.danger ? theme.colors.danger : theme.accent.accent)
                        .frame(maxWidth: .infinity, minHeight: 54)
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(V4RowPressStyle())
                    .overlay(alignment: .top) {
                        if index > 0 || title != nil {
                            Rectangle().fill(theme.colors.separator).frame(height: 1)
                        }
                    }
                }
            }
            .background(V4GlassBackground(RoundedRectangle(cornerRadius: 20, style: .continuous), style: .panel))
            .clipShape(RoundedRectangle(cornerRadius: 20, style: .continuous))

            Button(action: dismiss) {
                Text(verbatim: cancelTitle)
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.accent.accent)
                    .frame(maxWidth: .infinity, minHeight: 56)
                    .background(V4GlassBackground(RoundedRectangle(cornerRadius: 20, style: .continuous), style: .panel))
                    .contentShape(RoundedRectangle(cornerRadius: 20, style: .continuous))
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.98))
        }
        .padding(.horizontal, 10)
        .padding(.bottom, 28)
    }
}

enum V4SheetLayout {
    /// 底部面板最大宽度（比最宽的 iPhone 440pt 宽，只在 iPad 上生效）。
    static let maxPanelWidth: CGFloat = 520
}

/// 浮层容器：遮罩淡入（180ms）+ 面板自底部滑入（260ms，cubic-bezier(.2,.9,.3,1)）；
/// 退场遮罩淡出 240ms、面板滑出 260ms（cubic-bezier(.4,0,.6,1)），点遮罩关闭。
struct V4SheetHost<Panel: View>: ViewModifier {
    @Binding var isPresented: Bool
    let panel: () -> Panel

    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        content.overlay {
            ZStack(alignment: .bottom) {
                if isPresented {
                    theme.colors.overlay
                        .ignoresSafeArea()
                        .onTapGesture { close() }
                        .transition(.asymmetric(
                            insertion: .opacity.animation(V4Motion.eased(0.18)),
                            removal: .opacity.animation(.easeOut(duration: 0.24))
                        ))
                    panel()
                        // 021 FR-015：iPad 宽窗口 / 右栏里面板不铺满整宽，居中限宽（手机宽度不受影响）。
                        .frame(maxWidth: V4SheetLayout.maxPanelWidth)
                        .transition(.asymmetric(
                            insertion: .move(edge: .bottom).animation(V4Motion.sheetIn),
                            removal: .move(edge: .bottom).animation(V4Motion.sheetOut)
                        ))
                        .zIndex(1)
                }
            }
            .animation(V4Motion.sheetIn, value: isPresented)
        }
        // 021 FR-020：外接键盘 Esc 关闭。
        .v4EscapeCloses(isPresented) { close() }
    }

    private func close() {
        isPresented = false
    }
}

public extension View {
    /// 底部操作菜单。取消文案默认本地化 `cancel`。
    func v4ActionSheet(
        isPresented: Binding<Bool>,
        title: String? = nil,
        actions: [V4SheetAction],
        cancelTitle: String? = nil
    ) -> some View {
        modifier(V4SheetHost(isPresented: isPresented) {
            V4ActionSheetPanel(
                title: title,
                actions: actions,
                cancelTitle: cancelTitle ?? RedCodeL10n.string("cancel"),
                dismiss: { isPresented.wrappedValue = false }
            )
        })
    }

    /// 自定义底部面板（同一套进出场动画与遮罩）。
    func v4Sheet<Panel: View>(isPresented: Binding<Bool>, @ViewBuilder panel: @escaping () -> Panel) -> some View {
        modifier(V4SheetHost(isPresented: isPresented, panel: panel))
    }
}

// MARK: - 轻提示

/// 轻提示（原型 `.kit-toast.glass`）：顶部 64、玻璃胶囊、内边距 10/18、--fs-sm 500；
/// 弹出 200ms（0.88 → 1 + 淡入），1.7 秒后自动消失。
public struct V4ToastView: View {
    let text: String
    @Environment(\.v4Theme) private var theme

    public init(_ text: String) { self.text = text }

    public var body: some View {
        Text(verbatim: text)
            .font(theme.font(.sm, weight: .medium))
            .foregroundColor(theme.colors.text)
            .lineLimit(2)
            .multilineTextAlignment(.center)
            .padding(.vertical, 10)
            .padding(.horizontal, 18)
            .background(V4GlassBackground(Capsule(), style: .toast))
            .accessibilityAddTraits(.updatesFrequently)
    }
}

public enum V4ToastTiming {
    /// 显示时长（秒）。
    public static let duration: Double = 1.7
}

struct V4ToastHost: ViewModifier {
    @Binding var message: String?

    func body(content: Content) -> some View {
        content.overlay(alignment: .top) {
            ZStack {
                if let message {
                    V4ToastView(message)
                        .padding(.top, 64)
                        .transition(
                            .scale(scale: 0.88).combined(with: .opacity)
                                .animation(V4Motion.eased(0.2))
                        )
                        .task(id: message) {
                            try? await Task.sleep(nanoseconds: UInt64(V4ToastTiming.duration * 1_000_000_000))
                            guard !Task.isCancelled else { return }
                            withAnimation(V4Motion.eased(0.2)) { self.message = nil }
                        }
                        .allowsHitTesting(false)
                }
            }
            .animation(V4Motion.eased(0.2), value: message)
        }
    }
}

public extension View {
    /// 轻提示：赋值即显示，1.7 秒后自动清空；换成另一段文字会重新计时。
    func v4Toast(_ message: Binding<String?>) -> some View {
        modifier(V4ToastHost(message: message))
    }
}
