import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 联系人 Tab（011 T028，原型 `contacts.js` `contactsView`）：顶栏（扫一扫 / 标题 / 添加好友）、搜索框、
// 入口区（添加好友、好友申请 + 角标、我的群组、黑名单 + 人数）、字母分组列表（吸顶字母头）、字母索引条、
// 联系人总数；搜索时为“搜索结果 · N”平铺列表，无结果 / 无联系人为空态。
// 只负责显示，数据与动作由 `ContactsHomeView` 传入；离屏快照直接用它渲染。

/// 读取在线状态缓存：没有注入在线状态控制器（预览、快照、测试）时一律为 nil。
struct V4PresenceLookup<Content: View>: View {
    @ViewBuilder let content: (_ lookup: @escaping (String) -> UserPresence?) -> Content
    @Environment(\.presenceController) private var controller

    var body: some View {
        if let controller {
            V4PresenceLookupContent(controller: controller, content: content)
        } else {
            content { _ in nil }
        }
    }
}

private struct V4PresenceLookupContent<Content: View>: View {
    @ObservedObject var controller: PresenceController
    let content: (_ lookup: @escaping (String) -> UserPresence?) -> Content

    var body: some View {
        // 每轮查询完成时 `lastRefreshAt` 变化，相对时间（“X 分钟前”）随之重算。
        let _ = controller.lastRefreshAt
        content { controller.presence(for: $0) }
    }
}

struct V4ContactsTabContent<Avatar: View>: View {
    struct Entries {
        var pendingRequests: Int
        /// 黑名单人数；没有黑名单入口时为 nil，未加载时为 0（不显示数字）。
        var blockedCount: Int?
        var groupsEnabled: Bool
        var scanEnabled: Bool
    }

    struct Actions {
        var scan: () -> Void = {}
        var addFriend: () -> Void = {}
        var requests: () -> Void = {}
        var groups: () -> Void = {}
        var blocked: () -> Void = {}
        var open: (ContactSummary) -> Void = { _ in }
        var retry: () -> Void = {}
    }

    let contacts: [ContactSummary]
    @Binding var query: String
    let entries: Entries
    let isLoading: Bool
    let errorMessage: String?
    let actions: Actions
    var now = Date()
    @ViewBuilder let avatar: (ContactSummary) -> Avatar

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    private var isSearching: Bool { !query.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }

    var body: some View {
        V4PresenceLookup { lookup in
            VStack(spacing: 0) {
                topBar
                V4SearchField(RedCodeL10n.string("v4_contacts_search_placeholder"), text: $query)
                    .padding(.horizontal, 16)
                    .padding(.top, 4)
                    .padding(.bottom, 8)
                    .background(theme.colors.bg)
                    .accessibilityIdentifier("contacts.search")
                list(lookup: lookup)
            }
            .background(theme.colors.bg.ignoresSafeArea())
        }
    }

    private var topBar: some View {
        V4TopBar(RedCodeL10n.string("nav_contacts"), leading: {
            if entries.scanEnabled {
                V4BarButton(.icon("ct_scan"), accessibilityLabel: RedCodeL10n.string("discover_scan"), action: actions.scan)
                    .accessibilityIdentifier("contacts.scan")
            }
        }, trailing: {
            V4BarButton(.icon("user_plus"), accessibilityLabel: RedCodeL10n.string("contacts_add_friend"), action: actions.addFriend)
                .accessibilityIdentifier("contacts.more")
        })
    }

    @ViewBuilder
    private func list(lookup: @escaping (String) -> UserPresence?) -> some View {
        let filtered = V4ContactSearch.filter(contacts, query: query)
        let sections = ContactDirectory.sections(for: filtered)
        if staticRendering {
            VStack(spacing: 0) { listBody(filtered: filtered, sections: sections, lookup: lookup, proxy: nil) }
                .frame(maxWidth: .infinity, minHeight: 0, maxHeight: .infinity, alignment: .top)
                .clipped()
                .overlay(alignment: .trailing) { indexBar(sections: sections, proxy: nil) }
        } else {
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(spacing: 0, pinnedViews: [.sectionHeaders]) {
                        listBody(filtered: filtered, sections: sections, lookup: lookup, proxy: proxy)
                    }
                }
                .overlay(alignment: .trailing) { indexBar(sections: sections, proxy: proxy) }
            }
        }
    }

    @ViewBuilder
    private func listBody(
        filtered: [ContactSummary],
        sections: [ContactSection],
        lookup: @escaping (String) -> UserPresence?,
        proxy: ScrollViewProxy?
    ) -> some View {
        if let errorMessage {
            HStack(spacing: 8) {
                V4Icon("alert", size: .sm).foregroundColor(theme.colors.danger)
                Text(verbatim: errorMessage)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.danger)
                    .frame(maxWidth: .infinity, alignment: .leading)
                V4Pill(title: RedCodeL10n.string(isLoading ? "contacts_refreshing" : "retry"), busy: isLoading, action: actions.retry)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 8)
            .accessibilityIdentifier("contacts-error")
        }
        if isSearching {
            searchResults(filtered, lookup: lookup)
        } else {
            entryRows
            if contacts.isEmpty {
                if isLoading {
                    V4Loading()
                } else {
                    V4EmptyState(
                        icon: "user",
                        title: RedCodeL10n.string("v4_contacts_empty_title"),
                        message: RedCodeL10n.string("v4_contacts_empty_message"),
                        actionTitle: RedCodeL10n.string("contacts_add_friend"),
                        action: actions.addFriend
                    )
                    .padding(.top, 24)
                }
            } else {
                ForEach(sections) { section in
                    Section {
                        // 把 scrollTo 目标放在非吸顶的首行锚点上，避免 iOS 15/16 LazyVStack
                        // 跳转到吸顶 header 时卡住或回滚失败。
                        Color.clear
                            .frame(height: 0)
                            .id("contact-section-\(section.letter)")
                        ForEach(Array(section.contacts.enumerated()), id: \.element.userID) { index, contact in
                            row(contact, separator: index > 0, lookup: lookup)
                        }
                    } header: {
                        V4ContactLetterHeader(letter: section.letter)
                    }
                }
                Text(verbatim: RedCodeL10n.format("v4_contacts_total", contacts.count))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .frame(maxWidth: .infinity)
                    .padding(.top, 16)
                    .padding(.bottom, 6)
            }
        }
        Color.clear.frame(height: 24)
    }

    @ViewBuilder
    private func searchResults(_ filtered: [ContactSummary], lookup: @escaping (String) -> UserPresence?) -> some View {
        if filtered.isEmpty {
            V4EmptyState(
                icon: "search",
                title: RedCodeL10n.string("contacts_no_matching_contacts"),
                message: RedCodeL10n.string("v4_contacts_no_match_message"),
                actionTitle: RedCodeL10n.string("contacts_add_friend"),
                action: actions.addFriend
            )
            .padding(.top, 24)
        } else {
            Text(verbatim: RedCodeL10n.format("v4_contacts_search_results", filtered.count))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 14, leading: 16, bottom: 6, trailing: 16))
            ForEach(Array(filtered.sorted { $0.displayName.localizedCaseInsensitiveCompare($1.displayName) == .orderedAscending }.enumerated()), id: \.element.userID) { index, contact in
                row(contact, separator: index > 0, lookup: lookup)
            }
        }
    }

    private var entryRows: some View {
        VStack(spacing: 0) {
            V4SettingsRow(
                RedCodeL10n.string("contacts_add_friend"),
                leading: .tinted("user_plus", .blue),
                action: actions.addFriend
            )
            .accessibilityIdentifier("contacts.add-friend")
            V4SettingsRow(
                RedCodeL10n.string("v4_contacts_requests"),
                leading: .tinted("ct_user_check", .orange),
                trailing: .badgeChevron(entries.pendingRequests),
                separator: true,
                action: actions.requests
            )
            .accessibilityIdentifier("contacts.new-friends")
            if entries.groupsEnabled {
                V4SettingsRow(
                    RedCodeL10n.string("v4_contacts_my_groups"),
                    leading: .tinted("users", .green),
                    trailing: .chevron,
                    separator: true,
                    action: actions.groups
                )
                .accessibilityIdentifier("contacts.group-directory")
            }
            if let blocked = entries.blockedCount {
                V4SettingsRow(
                    RedCodeL10n.string("v4_contacts_blocked"),
                    leading: .tinted("ct_block", .gray),
                    trailing: blocked > 0 ? .value("\(blocked)", chevron: true) : .chevron,
                    separator: true,
                    action: actions.blocked
                )
                .accessibilityIdentifier("contacts.blocked")
            }
        }
        .background(theme.surfaces.section)
        .padding(.top, 4)
    }

    private func row(_ contact: ContactSummary, separator: Bool, lookup: (String) -> UserPresence?) -> some View {
        V4ContactRow(
            model: V4ContactRowModel(contact: contact, presence: lookup(contact.userID), now: now),
            separator: separator,
            action: { actions.open(contact) },
            avatar: { avatar(contact) }
        )
    }

    @ViewBuilder
    private func indexBar(sections: [ContactSection], proxy: ScrollViewProxy?) -> some View {
        if !isSearching, !sections.isEmpty {
            let letters = sections.map(\.letter)
            V4ContactIndexBar(available: Set(letters)) { letter in
                guard let target = ContactDirectory.resolveIndexTarget(letter: letter, availableLetters: letters) else { return }
                proxy?.scrollTo("contact-section-\(target)", anchor: .top)
            }
            .padding(.trailing, 2)
        }
    }
}
