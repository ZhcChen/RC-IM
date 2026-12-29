import SwiftUI

// 011 T031 收尾：登录页语言面板与字体协议弹窗换成 v4 外观（分组底 + 统一顶栏 + 关闭钮），行为不变。

/// 弹出页外框：分组底色、顶栏左侧关闭钮、可滚动内容（离屏渲染时为普通堆叠）。
struct V4SheetPage<Content: View>: View {
    let title: String
    let onClose: () -> Void
    var closeIdentifier = "v4-sheet-close"
    @ViewBuilder let content: () -> Content

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(
                title,
                style: .grouped,
                leading: {
                    V4BarButton(.icon("close"), accessibilityLabel: RedCodeL10n.string("close"), action: onClose)
                        .accessibilityIdentifier(closeIdentifier)
                },
                trailing: { EmptyView() }
            )
            V4ContactsScroll { content() }
        }
        .background(theme.surfaces.grouped.ignoresSafeArea())
    }
}

/// 登录页语言选择（正常版右上角入口）：与设置里的语言页同一个列表，选中立即切换并关闭。
struct V4LanguageSheet: View {
    @ObservedObject var store: AppLanguageStore
    let onClose: () -> Void

    var body: some View {
        V4SheetPage(title: RedCodeL10n.string("language"), onClose: onClose, closeIdentifier: "auth-language-close") {
            V4LanguageContent(languages: AppFeatureFlags.selectableLanguages(), selected: store.selection) { language in
                store.select(language)
                onClose()
            }
        }
        .accessibilityIdentifier("auth-language-sheet")
    }
}
