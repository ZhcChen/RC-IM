import SwiftUI
import RedCodeNetworking

// 群封禁名单（D15）：群管理里的“封禁名单”子页，仅群主/管理员可进入。
// 数据与动作在 `GroupBanListController`；本文件只负责装配与展示。

// MARK: - 展示模型

struct V4GroupBanItem: Identifiable, Equatable {
    let id: String
    let name: String
    let avatarObjectKey: String?
    let avatarURL: String?
    /// 封禁原因；没有原因时为 nil。
    let reason: String?
    /// “封禁时间 · 操作者”一行。
    let meta: String
    /// “永久”或“到期时间”。
    let expiry: String
    let isPermanent: Bool

    init(_ ban: GroupBan) {
        id = ban.userID
        name = ban.displayName
        avatarObjectKey = ban.avatarObjectKey
        avatarURL = ban.avatarURL
        if let text = ban.reason?.trimmingCharacters(in: .whitespacesAndNewlines).groupTrimmedNonEmpty {
            reason = RedCodeL10n.format("v4_gm_bans_reason", text)
        } else {
            reason = nil
        }
        var parts: [String] = []
        let time = groupTimeText(ban.bannedAt)
        if !time.isEmpty { parts.append(RedCodeL10n.format("v4_gm_bans_banned_at", time)) }
        if let operatorName = ban.operatorName { parts.append(RedCodeL10n.format("v4_gm_bans_by", operatorName)) }
        meta = parts.joined(separator: " · ")
        isPermanent = ban.isPermanent
        expiry = ban.expiresAt.map { RedCodeL10n.format("v4_gm_bans_until", groupTimeText($0)) }
            ?? RedCodeL10n.string("v4_gm_bans_permanent")
    }
}

// MARK: - 页面内容

struct V4GroupBansContent: View {
    struct Actions {
        var back: () -> Void = {}
        var retry: () -> Void = {}
        var loadMore: () -> Void = {}
        var unban: (V4GroupBanItem) -> Void = { _ in }
    }

    let items: [V4GroupBanItem]
    let total: Int
    let phase: GroupBanListController.Phase
    let hasMore: Bool
    let isLoadingMore: Bool
    let busyUserID: String?
    /// 已有数据时加载更多 / 解封失败的提示。
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4GroupPage(
            title: RedCodeL10n.string("v4_gm_bans_title"),
            subtitle: phase == .loaded && total > 0 ? RedCodeL10n.format("v4_gm_bans_total", total) : nil,
            onBack: actions.back
        ) { EmptyView() } content: {
            switch phase {
            case .idle, .loading:
                V4GroupSkeleton(rows: 5).padding(.top, 8)
            case let .failed(message):
                V4EmptyState(
                    icon: "alert", title: RedCodeL10n.string("v4_gm_bans_error"), message: message,
                    actionTitle: RedCodeL10n.string("group_retry"), tone: .error, action: actions.retry
                )
            case .loaded:
                loaded
            }
        }
    }

    @ViewBuilder
    private var loaded: some View {
        if items.isEmpty {
            if let errorMessage { V4GroupErrorText(text: errorMessage) }
            V4EmptyState(
                icon: "dp_ban", title: RedCodeL10n.string("v4_gm_bans_empty_title"),
                message: RedCodeL10n.string("v4_gm_bans_empty_text")
            )
        } else {
            if let errorMessage { V4GroupErrorText(text: errorMessage) }
            V4Section(footer: RedCodeL10n.string("v4_gm_bans_footer")) {
                LazyVStack(spacing: 0) {
                    ForEach(Array(items.enumerated()), id: \.element.id) { index, item in
                        row(item)
                            .overlay(alignment: .top) {
                                if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 66) }
                            }
                    }
                    if hasMore {
                        // 滚动到列表底部时自动取下一页；失败后保留按钮重试。
                        Button(action: actions.loadMore) {
                            Group {
                                if isLoadingMore {
                                    V4Spinner(size: 18)
                                } else {
                                    Text(verbatim: RedCodeL10n.string(errorMessage != nil ? "group_retry" : "group_load_more"))
                                        .font(theme.font(.md, weight: .medium))
                                        .foregroundColor(theme.accent.accent)
                                }
                            }
                            .frame(maxWidth: .infinity, minHeight: 44)
                        }
                        .buttonStyle(.plain)
                        .disabled(isLoadingMore)
                        .onAppear { if errorMessage == nil { actions.loadMore() } }
                        .accessibilityIdentifier("v4-group-bans-more")
                    }
                }
            }
            .padding(.top, 6)
        }
    }

    private func row(_ item: V4GroupBanItem) -> some View {
        HStack(alignment: .top, spacing: 12) {
            V4ChatAvatarView(
                subject: .user(id: item.id), objectKey: item.avatarObjectKey, avatarURL: item.avatarURL, name: item.name,
                colorSeed: item.id, size: 42, context: avatars.context, presenceUserID: nil
            )
            VStack(alignment: .leading, spacing: 3) {
                HStack(alignment: .firstTextBaseline, spacing: 6) {
                    Text(verbatim: item.name)
                        .font(theme.font(.lg, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                        .layoutPriority(1)
                    V4GroupTag(text: item.expiry, kind: item.isPermanent ? .muted : .plain)
                }
                if let reason = item.reason {
                    Text(verbatim: reason)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.text)
                        .fixedSize(horizontal: false, vertical: true)
                }
                if !item.meta.isEmpty {
                    Text(verbatim: item.meta)
                        .font(theme.font(.xs))
                        .foregroundColor(theme.colors.textSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            V4Pill(title: RedCodeL10n.string("v4_gm_bans_unban"), busy: busyUserID == item.id) { actions.unban(item) }
                .disabled(busyUserID != nil)
                .accessibilityIdentifier("v4-group-unban-\(item.id)")
        }
        .padding(EdgeInsets(top: 10, leading: 14, bottom: 10, trailing: 14))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("v4-group-ban-\(item.id)")
    }
}

// MARK: - 容器

struct V4GroupBansView: View {
    let host: V4GroupHost
    @StateObject private var bans: GroupBanListController
    @State private var unbanTarget: V4GroupBanItem?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost, bansController: GroupBanListController) {
        self.host = host
        _bans = StateObject(wrappedValue: bansController)
    }

    var body: some View {
        var actions = V4GroupBansContent.Actions()
        actions.back = { dismiss() }
        actions.retry = { Task { await load() } }
        actions.loadMore = { Task { await loadMore() } }
        actions.unban = { unbanTarget = $0 }
        return V4GroupBansContent(
            items: bans.bans.map(V4GroupBanItem.init), total: bans.total, phase: bans.phase, hasMore: bans.hasMore,
            isLoadingMore: bans.isLoadingMore, busyUserID: bans.busyUserID, errorMessage: bans.errorMessage,
            actions: actions, avatars: host.avatars
        )
        .v4Toast($bans.toast)
        .alert(
            unbanTarget.map { RedCodeL10n.format("v4_gm_bans_unban_title", $0.name) } ?? "",
            isPresented: Binding(get: { unbanTarget != nil }, set: { if !$0 { unbanTarget = nil } })
        ) {
            Button(RedCodeL10n.string("v4_gm_bans_unban"), role: .destructive) {
                if let target = unbanTarget { Task { await unban(target) } }
                unbanTarget = nil
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) { unbanTarget = nil }
        } message: {
            Text(verbatim: RedCodeL10n.string("v4_gm_bans_unban_body"))
        }
        .task { await load() }
    }

    private func load() async {
        guard let token = host.authController.groupToken else { return }
        await bans.load(token: token)
    }

    private func loadMore() async {
        guard let token = host.authController.groupToken else { return }
        await bans.loadMore(token: token)
    }

    private func unban(_ item: V4GroupBanItem) async {
        guard host.policy.canManage, let token = host.authController.groupToken else { return }
        await bans.unban(userID: item.id, token: token)
    }
}
