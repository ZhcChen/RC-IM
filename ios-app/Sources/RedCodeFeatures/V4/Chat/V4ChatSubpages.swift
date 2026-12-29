import SwiftUI
import RedCodeNetworking

// v4 聊天子页（011 T027 第二部分 2a）：转发选择页、已读详情页、媒体预览外框。
// 只换视图，数据与动作沿用 `MessageForwardController` / `MessageReadsController` / `MediaPreviewController`。

// MARK: - 转发页

/// 转发页（原型 `forwardView`）：顶栏“取消 · 转发给…”、搜索框、“最近聊天”列表（头像 42、右侧复选圈）；
/// 选中后底部出现已选头像条 + 附言输入 + 带数量的发送键。
struct V4ForwardView: View {
    @ObservedObject var authController: AuthController
    @StateObject var controller: MessageForwardController
    let context: ChatAvatarContext
    let onClose: () -> Void
    /// 全部成功：参数为转发到的会话数（调用方提示后返回聊天）。
    let onDone: (Int) -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(
                RedCodeL10n.string("v4_forward_title"),
                leading: {
                    V4BarButton(.text(RedCodeL10n.string("chat_cancel")), action: onClose)
                        .accessibilityIdentifier("forward-cancel")
                },
                trailing: { EmptyView() }
            )
            V4SearchField(RedCodeL10n.string("chat_search_conversations"), text: $controller.query)
                .padding(.horizontal, 16)
                .padding(.bottom, 6)
            content
        }
        .background(theme.colors.bg.ignoresSafeArea())
        .overlay(alignment: .bottom) { dock }
        .overlay(alignment: .top) {
            if let error = controller.errorMessage {
                V4ChatErrorBanner(message: controller.forwardedCount > 0
                    ? RedCodeL10n.format("chat_forward_completed", controller.forwardedCount, RedCodeL10n.format("chat_forward_partial_failure", error))
                    : error
                ) {
                    controller.resetAfterSuccess()
                }
                .padding(.horizontal, 12)
                .padding(.top, 108)
                .accessibilityIdentifier("forward-error")
            }
        }
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
        .task { await controller.loadTargets() }
    }

    @ViewBuilder
    private var content: some View {
        if controller.isLoading && controller.chats.isEmpty {
            V4Loading(RedCodeL10n.string("chat_loading")).frame(maxHeight: .infinity)
        } else if let loadError = controller.loadError, controller.chats.isEmpty {
            V4ErrorState(title: loadError, retryTitle: RedCodeL10n.string("chat_retry")) {
                Task { await controller.loadTargets() }
            }
            .frame(maxHeight: .infinity)
            .accessibilityIdentifier("forward-load-error")
        } else if controller.filteredChats.isEmpty {
            V4EmptyState(icon: "search", title: RedCodeL10n.string("chat_no_forward_targets"))
                .frame(maxHeight: .infinity)
        } else if staticRendering {
            list.frame(maxHeight: .infinity, alignment: .top).clipped()
        } else {
            ScrollView { list }
        }
    }

    private var list: some View {
        LazyVStack(spacing: 0) {
            Text(verbatim: RedCodeL10n.string("v4_forward_recent").uppercased())
                .font(theme.font(.xs, weight: .semibold))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 10, leading: 16, bottom: 6, trailing: 16))
            ForEach(Array(controller.filteredChats.enumerated()), id: \.element.roomID) { index, chat in
                row(chat, showsSeparator: index > 0)
            }
            Color.clear.frame(height: 130)
        }
    }

    private func title(_ chat: ChatSummary) -> String {
        chat.roomType == .favorite ? RedCodeL10n.string("chat_favorite_chat") : RedCodeUserText.localizedConversationName(chat.displayName)
    }

    private func row(_ chat: ChatSummary, showsSeparator: Bool) -> some View {
        let selected = controller.selectedRoomIDs.contains(chat.roomID)
        let name = title(chat)
        return Button {
            withAnimation(V4Motion.eased(0.16)) { controller.toggleTarget(chat.roomID) }
        } label: {
            HStack(spacing: 12) {
                V4ChatAvatarView(chat: chat, title: name, size: 42, context: context, showsPresence: false)
                VStack(alignment: .leading, spacing: 1) {
                    Text(verbatim: name)
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                    subtitle(chat)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                V4Check(isOn: selected)
            }
            .padding(.horizontal, 14)
            .frame(minHeight: 58)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .disabled(controller.isSubmitting)
        .overlay(alignment: .top) {
            if showsSeparator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 68)
            }
        }
        .accessibilityLabel(Text(verbatim: RedCodeL10n.format(selected ? "chat_deselect" : "chat_select", name)))
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier("forward-target-\(chat.roomID)")
    }

    @ViewBuilder
    private func subtitle(_ chat: ChatSummary) -> some View {
        switch chat.roomType {
        case .favorite:
            secondary(RedCodeL10n.string("v4_forward_saved_hint"))
        case .privateChat:
            V4PresenceStatusText(userID: chat.friendUserID)
        case .group, .unknown:
            let preview = chat.lastMessagePreview.isEmpty ? "" : RedCodeUserText.localizedSummary(chat.lastMessagePreview)
            if !preview.isEmpty { secondary(preview) }
        }
    }

    private func secondary(_ text: String) -> some View {
        Text(verbatim: text)
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.textSecondary)
            .lineLimit(1)
    }

    /// 底部（原型 `.cdock.fwd-dock`）：自下而上的底色渐变，已选头像 28 + “n 个聊天”，附言胶囊 + 发送键（带数量）。
    @ViewBuilder
    private var dock: some View {
        let selected = controller.selectedChats
        if !selected.isEmpty {
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 4) {
                    ForEach(selected.prefix(8), id: \.roomID) { chat in
                        V4ChatAvatarView(chat: chat, title: title(chat), size: 28, context: context, showsPresence: false)
                    }
                    Text(verbatim: RedCodeL10n.format("v4_forward_selected_chats", selected.count))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .padding(.leading, 4)
                }
                .padding(.horizontal, 4)
                HStack(alignment: .bottom, spacing: 8) {
                    if controller.supportsNote {
                        noteField
                    } else {
                        Spacer(minLength: 0)
                    }
                    sendButton(count: selected.count)
                }
            }
            .padding(.horizontal, 10)
            .padding(.top, 26)
            .padding(.bottom, 10)
            .background(
                LinearGradient(
                    stops: [.init(color: theme.colors.bg.opacity(0), location: 0), .init(color: theme.colors.bg, location: 0.18)],
                    startPoint: .top,
                    endPoint: .bottom
                )
                .ignoresSafeArea(edges: .bottom)
            )
            .transition(.move(edge: .bottom).combined(with: .opacity))
        }
    }

    private var noteField: some View {
        ZStack(alignment: .leading) {
            if controller.note.isEmpty {
                Text(verbatim: RedCodeL10n.string("v4_forward_note_placeholder"))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            if staticRendering {
                Text(verbatim: controller.note).foregroundColor(theme.colors.text)
            } else {
                TextField("", text: $controller.note)
                    .textFieldStyle(.plain)
                    .foregroundColor(theme.colors.text)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_forward_note_placeholder")))
                    .accessibilityIdentifier("forward-note")
            }
        }
        .font(theme.font(.md))
        .padding(.horizontal, 16)
        .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
        .background(V4GlassBackground(Capsule(), style: .bar))
    }

    private func sendButton(count: Int) -> some View {
        Button {
            guard let token = authController.session?.token else { return }
            Task {
                await controller.submit(token: token)
                if controller.errorMessage == nil, controller.forwardedCount > 0 {
                    onDone(controller.forwardedCount)
                }
            }
        } label: {
            ZStack(alignment: .topTrailing) {
                Group {
                    if controller.isSubmitting {
                        V4Spinner(size: 20)
                    } else {
                        V4Icon("send", size: .md)
                    }
                }
                .foregroundColor(.white)
                .frame(width: 44, height: 44)
                .background(Circle().fill(theme.accent.accent))
                Text(verbatim: "\(count)")
                    .font(.system(size: 11, weight: .bold).monospacedDigit())
                    .foregroundColor(theme.accent.accent)
                    .padding(.horizontal, 5)
                    .frame(minWidth: 18, minHeight: 18)
                    .background(Capsule().fill(theme.colors.bg))
                    .offset(x: 4, y: -4)
            }
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.92))
        .disabled(controller.isSubmitting)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_forward_send")))
        .accessibilityIdentifier("forward-submit")
    }
}

// MARK: - 已读详情

/// 已读详情页（原型 `readsView`）：分组底色、顶部壁纸卡片里显示这条消息；
/// 群聊为“已读 n / 未读 n”分段 + 成员列表（已读带时间）；私聊为“已读时间”：对方一行，已读显示时间，否则“已送达，对方尚未查看”。
struct V4MessageReadsPage<Preview: View>: View {
    @ObservedObject var authController: AuthController
    @StateObject var controller: MessageReadsController
    let message: ChatMessage
    let isGroup: Bool
    /// 私聊对方（名字已按备注优先解析）。
    var peer: (userID: String?, name: String, objectKey: String?, avatarURL: String?)? = nil
    /// 好友备注（userID -> 备注）。
    var remarks: [String: String] = [:]
    let context: ChatAvatarContext
    let onClose: () -> Void
    @ViewBuilder let preview: () -> Preview

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(
                RedCodeL10n.string(isGroup ? "chat_read_details" : "v4_chat_read_time"),
                style: .grouped,
                leading: {
                    V4BarButton(.back(count: nil), action: onClose).accessibilityIdentifier("reads-back")
                },
                trailing: { EmptyView() }
            )
            if staticRendering {
                page.frame(maxHeight: .infinity, alignment: .top).clipped()
            } else {
                ScrollView { page }
            }
        }
        .background(theme.surfaces.grouped.ignoresSafeArea())
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
        .task { await reload() }
    }

    private func reload() async {
        guard let token = authController.session?.token else { return }
        await controller.refresh(token: token)
    }

    private var page: some View {
        VStack(spacing: 0) {
            preview()
                .allowsHitTesting(false)
                .padding(EdgeInsets(top: 10, leading: 10, bottom: 12, trailing: 10))
                .frame(maxWidth: .infinity)
                .background(V4ChatWallpaper())
                .clipShape(RoundedRectangle(cornerRadius: 18, style: .continuous))
                .padding(EdgeInsets(top: 8, leading: 16, bottom: 14, trailing: 16))
            bodyContent
            Color.clear.frame(height: 40)
        }
    }

    @ViewBuilder
    private var bodyContent: some View {
        if controller.isLoading && controller.readUsers.isEmpty && controller.members.isEmpty {
            VStack(spacing: 12) {
                V4Spinner(size: 28)
                Text(verbatim: RedCodeL10n.string("chat_loading_read_status"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .padding(.vertical, 80)
            .accessibilityIdentifier("reads-loading")
        } else if let error = controller.errorMessage {
            V4ErrorState(title: error, retryTitle: RedCodeL10n.string("chat_retry")) {
                Task { await reload() }
            }
            .padding(.top, 30)
            .accessibilityIdentifier("reads-error")
        } else if let restriction = controller.restriction {
            // 015 FR-013：名单受限时显示“不可查看”，不显示已读/未读分段（避免“全员未读”与双勾矛盾）。
            V4EmptyState(
                icon: "lock",
                title: RedCodeL10n.string("v4_reads_restricted_title"),
                message: V4ReadsModel.restrictedText(restriction)
            )
            .padding(.top, 24)
            .accessibilityIdentifier("reads-restricted")
        } else if isGroup {
            groupContent
        } else {
            privateContent
        }
    }

    // MARK: 群聊

    @ViewBuilder
    private var groupContent: some View {
        let read = V4ReadsModel.readRows(readers: controller.readUsers, members: controller.members, remarks: remarks)
        let unread = V4ReadsModel.unreadRows(members: controller.unreadMembers, remarks: remarks)
        V4SegmentedControl(
            [
                V4SegmentItem(id: MessageReadsTab.read, title: RedCodeL10n.format("v4_reads_tab_read", read.count)),
                V4SegmentItem(id: MessageReadsTab.unread, title: RedCodeL10n.format("v4_reads_tab_unread", unread.count)),
            ],
            selection: $controller.tab
        )
        .padding(.horizontal, 16)
        .padding(.bottom, 8)
        .accessibilityIdentifier("reads-tabs")
        let rows = controller.tab == .read ? read : unread
        if rows.isEmpty {
            V4EmptyState(
                icon: controller.tab == .read ? "clock" : "checks",
                title: RedCodeL10n.string(controller.tab == .read ? "v4_reads_empty_read_title" : "v4_reads_empty_unread_title"),
                message: RedCodeL10n.string(controller.tab == .read ? "v4_reads_empty_read_text" : "v4_reads_empty_unread_text")
            )
            .padding(.top, 24)
        } else {
            V4Section {
                ForEach(Array(rows.enumerated()), id: \.element.id) { index, row in
                    memberRow(row, showsSeparator: index > 0)
                        .accessibilityIdentifier(controller.tab == .read ? "reads-member-\(row.userID)" : "reads-unread-\(row.userID)")
                }
            }
        }
    }

    private func memberRow(_ row: V4ReadsRow, showsSeparator: Bool) -> some View {
        HStack(spacing: 12) {
            V4ChatAvatarView(
                subject: .user(id: row.userID),
                objectKey: row.avatarObjectKey,
                avatarURL: row.avatarURL,
                name: row.name,
                colorSeed: row.userID,
                size: 40,
                context: context
            )
            VStack(alignment: .leading, spacing: 1) {
                HStack(alignment: .firstTextBaseline, spacing: 6) {
                    Text(verbatim: row.name)
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                    if let original = row.originalName {
                        Text(verbatim: original)
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                }
                Text(verbatim: row.subtitle ?? RedCodeL10n.string("v4_reads_member"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            if let time = row.time {
                Text(verbatim: time)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 8)
        .frame(minHeight: 56)
        .overlay(alignment: .top) {
            if showsSeparator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 66)
            }
        }
    }

    // MARK: 私聊

    @ViewBuilder
    private var privateContent: some View {
        let status = V4ReadsModel.privateStatus(message: message, readers: controller.readUsers, peerID: peer?.userID)
        let isRead: Bool = {
            if case .read = status { return true }
            return false
        }()
        let detail: String = {
            switch status {
            case let .read(date?): return RedCodeL10n.format("v4_reads_private_read", V4ReadTime.label(date))
            case .read(nil): return RedCodeL10n.string("v4_reads_private_read_unknown")
            case .delivered: return RedCodeL10n.string("v4_reads_private_delivered")
            case .sending: return RedCodeL10n.string("v4_reads_private_sending")
            }
        }()
        V4Section(RedCodeL10n.string(isRead ? "chat_read" : "chat_unread")) {
            HStack(spacing: 12) {
                V4ChatAvatarView(
                    subject: .user(id: peer?.userID),
                    objectKey: peer?.objectKey,
                    avatarURL: peer?.avatarURL,
                    name: peer?.name ?? "",
                    colorSeed: peer?.userID,
                    size: 40,
                    context: context
                )
                VStack(alignment: .leading, spacing: 1) {
                    Text(verbatim: peer?.name ?? "")
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                    Text(verbatim: detail)
                        .font(theme.font(.sm))
                        .foregroundColor(isRead ? theme.accent.accent : theme.colors.textSecondary)
                        .lineLimit(1)
                        .accessibilityIdentifier("reads-private-status")
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 8)
            .frame(minHeight: 56)
        }
    }
}

// MARK: - 媒体预览外框

/// 媒体预览的顶栏与底栏（原型 `mediaView`）：黑底；顶栏左关闭、中间发送者名（备注优先）+ 日期时间与“i/n”、右侧“更多”；
/// 底部多张时圆点指示，下方半透明胶囊：转发 / 保存 / 在聊天中定位。没有对应动作时按钮隐藏。
struct V4MediaPreviewChrome: View {
    let senderName: String?
    let dateText: String?
    let counter: String?
    let pageCount: Int
    let currentIndex: Int
    var canSave = true
    let onClose: () -> Void
    var onMore: (() -> Void)? = nil
    var onForward: (() -> Void)? = nil
    var onSave: (() -> Void)? = nil
    var onLocate: (() -> Void)? = nil

    var body: some View {
        VStack(spacing: 0) {
            topBar
            Spacer(minLength: 0)
            bottom
        }
    }

    private var topBar: some View {
        ZStack {
            HStack {
                circle("close", label: RedCodeL10n.string("close_preview"), action: onClose)
                    .accessibilityIdentifier("media.preview.close")
                Spacer(minLength: 0)
                if let onMore {
                    circle("more_h", label: RedCodeL10n.string("v4_media_more"), action: onMore)
                        .accessibilityIdentifier("media.preview.more")
                }
            }
            VStack(spacing: 1) {
                if let senderName, !senderName.isEmpty {
                    Text(verbatim: senderName)
                        .font(.system(size: V4TextSize.md.points, weight: .semibold))
                        .foregroundColor(.white)
                        .lineLimit(1)
                }
                let sub = [dateText, counter].compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: " · ")
                if !sub.isEmpty {
                    Text(verbatim: sub)
                        .font(.system(size: V4TextSize.xs.points))
                        .foregroundColor(.white.opacity(0.7))
                        .lineLimit(1)
                        .accessibilityIdentifier("media.preview.counter")
                }
            }
            .frame(maxWidth: 230)
        }
        .padding(.horizontal, V4Spacing.topBarPadding)
        .frame(height: V4Spacing.topBarHeight)
    }

    private var bottom: some View {
        VStack(spacing: 12) {
            if pageCount > 1 && pageCount <= 12 {
                HStack(spacing: 6) {
                    ForEach(0..<pageCount, id: \.self) { index in
                        Capsule()
                            .fill(index == currentIndex ? Color.white : Color.white.opacity(0.35))
                            .frame(width: index == currentIndex ? 18 : 6, height: 6)
                    }
                }
                .animation(V4Motion.standard, value: currentIndex)
            }
            let actions = [
                onForward.map { ("forward", RedCodeL10n.string("chat_forward"), "media.preview.forward", $0) },
                onSave.map { ("download", RedCodeL10n.string("v4_media_save"), "media.preview.save", $0) },
                onLocate.map { ("chats", RedCodeL10n.string("v4_media_locate"), "media.preview.locate", $0) },
            ].compactMap { $0 }
            if !actions.isEmpty {
                HStack(spacing: 0) {
                    ForEach(actions, id: \.2) { icon, title, id, action in
                        Button(action: action) {
                            VStack(spacing: 1) {
                                V4Icon(icon, size: .md)
                                Text(verbatim: title)
                                    .font(.system(size: 10.5, weight: .semibold))
                                    .lineLimit(1)
                            }
                            .foregroundColor(id == "media.preview.save" && !canSave ? .white.opacity(0.4) : .white)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .contentShape(Capsule())
                        }
                        .buttonStyle(V4PressScaleStyle(scale: 0.94))
                        .disabled(id == "media.preview.save" && !canSave)
                        .accessibilityIdentifier(id)
                    }
                }
                .padding(4)
                .frame(height: 60)
                .background(Capsule().fill(Color.white.opacity(0.12)))
            }
        }
        .padding(EdgeInsets(top: 10, leading: 16, bottom: 30, trailing: 16))
    }

    private func circle(_ icon: String, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            V4Icon(icon, points: 22)
                .foregroundColor(.white)
                .frame(width: 36, height: 36)
                .background(Circle().fill(Color.white.opacity(0.14)))
                .contentShape(Circle())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.92))
        .accessibilityLabel(Text(verbatim: label))
    }
}
