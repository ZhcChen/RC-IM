import SwiftUI
import RedCodeNetworking

// v4 群组模块页面（一）：我的群组、建群两步（选人 / 群信息）、添加成员选人、通过链接加群页。
// 只负责显示，数据与动作由容器传入（快照直接渲染这些部件）。

/// 头像工厂：群 / 成员头像统一走 `V4ChatAvatarView`（有对象键时异步取图，否则首字母渐变）。
@MainActor
struct V4GroupAvatars {
    var context: ChatAvatarContext = .empty
    var userAvatars: [String: (objectKey: String?, url: String?)] = [:]

    init(context: ChatAvatarContext = .empty, members: [RoomMember] = [], contacts: [ContactSummary] = []) {
        self.context = context
        for contact in contacts { userAvatars[contact.userID] = (contact.avatarObjectKey, contact.avatarURL) }
        for member in members { userAvatars[member.userID] = (member.avatarObjectKey, member.avatarURL) }
    }

    func user(_ id: String, _ name: String, size: CGFloat, presence: Bool = false) -> V4ChatAvatarView {
        let info = userAvatars[id]
        return V4ChatAvatarView(
            subject: .user(id: id), objectKey: info?.objectKey ?? nil, avatarURL: info?.url ?? nil, name: name,
            colorSeed: id, size: size, context: context, presenceUserID: presence ? id : nil
        )
    }

    func room(_ id: String, _ name: String, objectKey: String?, url: String?, size: CGFloat) -> V4ChatAvatarView {
        V4ChatAvatarView(subject: .room(id: id), objectKey: objectKey, avatarURL: url, name: name, colorSeed: id, size: size, context: context)
    }
}

// MARK: - 我的群组

struct V4GroupListContent: View {
    struct Actions {
        var back: () -> Void = {}
        var create: () -> Void = {}
        var joinByLink: (() -> Void)? = {}
        var invitations: () -> Void = {}
        var open: (V4GroupListItem) -> Void = { _ in }
        var retry: () -> Void = {}
    }

    let items: [V4GroupListItem]
    @Binding var tab: V4GroupListTab
    @Binding var query: String
    let pendingInvitations: Int
    let isLoading: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    private var created: [V4GroupListItem] { items.filter(\.isOwner) }
    private var joined: [V4GroupListItem] { items.filter { !$0.isOwner } }

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("v4_groups_title"), onBack: actions.back) {
            V4BarButton(.icon("plus"), accessibilityLabel: RedCodeL10n.string("group_create"), action: actions.create)
                .accessibilityIdentifier("v4-groups-create")
        } content: {
            entries
            if isLoading && items.isEmpty {
                V4GroupSkeleton(rows: 5)
            } else if let errorMessage, items.isEmpty {
                V4EmptyState(
                    icon: "alert", title: RedCodeL10n.string("v4_groups_load_failed"), message: errorMessage,
                    actionTitle: RedCodeL10n.string("group_retry"), tone: .error, action: actions.retry
                )
            } else if items.isEmpty {
                V4EmptyState(
                    icon: "users", title: RedCodeL10n.string("v4_groups_empty_title"),
                    message: RedCodeL10n.string("v4_groups_empty_text"),
                    actionTitle: RedCodeL10n.string("group_create"), action: actions.create
                )
            } else {
                V4SegmentedControl(
                    [
                        V4SegmentItem(id: V4GroupListTab.joined, title: RedCodeL10n.format("v4_groups_tab_joined", joined.count)),
                        V4SegmentItem(id: V4GroupListTab.created, title: RedCodeL10n.format("v4_groups_tab_created", created.count)),
                    ],
                    selection: $tab
                )
                .padding(.horizontal, 16)
                .padding(.bottom, 12)
                V4SearchField(RedCodeL10n.string("group_search_groups"), text: $query)
                    .padding(.horizontal, 16)
                    .padding(.bottom, 12)
                list
            }
        }
    }

    private var entries: some View {
        V4Section {
            V4SettingsRow(RedCodeL10n.string("group_create"), leading: .tinted("users", .blue), trailing: .chevron, action: actions.create)
            if let joinByLink = actions.joinByLink {
                V4SettingsRow(
                    RedCodeL10n.string("v4_groups_join_by_link"), leading: .tinted("link", .teal), trailing: .chevron,
                    separator: true, action: joinByLink
                )
                .accessibilityIdentifier("v4-groups-join-link")
            }
            V4SettingsRow(
                RedCodeL10n.string("group_invitations"), leading: .tinted("inbox", .orange), trailing: .badgeChevron(pendingInvitations),
                separator: true, action: actions.invitations
            )
            .accessibilityIdentifier("v4-groups-invitations")
        }
    }

    @ViewBuilder
    private var list: some View {
        let source = tab == .created ? created : joined
        let shown = V4GroupListItem.filter(source, query: query)
        if source.isEmpty {
            V4EmptyState(
                icon: tab == .created ? "crown" : "users",
                title: RedCodeL10n.string(tab == .created ? "v4_groups_empty_created" : "v4_groups_empty_joined"),
                message: RedCodeL10n.string(tab == .created ? "v4_groups_empty_created_text" : "v4_groups_empty_joined_text"),
                actionTitle: tab == .created ? RedCodeL10n.string("group_create") : nil,
                action: tab == .created ? actions.create : nil
            )
        } else if shown.isEmpty {
            V4EmptyState(icon: "search", title: RedCodeL10n.string("v4_groups_no_match"))
        } else {
            V4Section(footer: RedCodeL10n.string("v4_groups_list_footer")) {
                ForEach(Array(shown.enumerated()), id: \.element.id) { index, item in
                    row(item, separator: index > 0)
                }
            }
        }
    }

    private func row(_ item: V4GroupListItem, separator: Bool) -> some View {
        Button { actions.open(item) } label: {
            HStack(spacing: 12) {
                avatars.room(item.roomID, item.name, objectKey: item.avatarObjectKey, url: item.avatarURL, size: 46)
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 4) {
                        Text(verbatim: item.name)
                            .font(theme.font(.md, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        if item.isMuted { V4Icon("mute", size: .xs).foregroundColor(theme.colors.textTertiary) }
                    }
                    Text(verbatim: item.memberCount.map { RedCodeL10n.format("group_member_count", $0) } ?? RedCodeL10n.string("group_member_count_unknown"))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                if item.isOwner { V4GroupTag.role(.owner) }
                V4Icon("next", size: .xs).foregroundColor(theme.colors.textTertiary)
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 72) }
        }
        .accessibilityIdentifier("v4-group-row-\(item.roomID)")
    }
}

// MARK: - 选人（建群第一步 / 添加成员）

struct V4GroupPickPerson: Identifiable, Equatable {
    var id: String { userID }
    let userID: String
    let title: String
    let originalName: String?
    let handle: String?
    /// 不可选的原因（已在群中等）。
    let disabledNote: String?

    /// 移出成员选择：成员行（备注优先）→ 选择项。
    init(row: V4GroupMemberRowModel, disabledNote: String? = nil) {
        userID = row.userID
        title = row.title
        originalName = row.originalName
        handle = row.handle
        self.disabledNote = disabledNote
    }

    init(contact: ContactSummary, disabledNote: String? = nil) {
        userID = contact.userID
        title = contact.displayName
        let remark = contact.remark?.trimmingCharacters(in: .whitespacesAndNewlines)
        let nickname = contact.nickname?.trimmingCharacters(in: .whitespacesAndNewlines)
        originalName = (remark?.isEmpty == false && nickname?.isEmpty == false && nickname != remark) ? nickname : nil
        handle = GroupPolicy.accountLine(username: contact.username)
        self.disabledNote = disabledNote
    }

    /// 搜索：显示名（备注优先）/ 原昵称 / 账号，去重音、忽略大小写，可带 @。
    static func filter(_ people: [V4GroupPickPerson], query: String) -> [V4GroupPickPerson] {
        func fold(_ text: String) -> String { text.folding(options: [.caseInsensitive, .diacriticInsensitive], locale: nil) }
        var needle = fold(query.trimmingCharacters(in: .whitespacesAndNewlines))
        if needle.hasPrefix("@") { needle.removeFirst() }
        guard !needle.isEmpty else { return people }
        return people.filter { person in
            [person.title, person.originalName, person.handle.map { String($0.dropFirst()) }].contains { field in
                field.map { fold($0).contains(needle) } ?? false
            }
        }
    }
}

struct V4GroupPickContent: View {
    let title: String
    let subtitle: String
    let placeholder: String
    let people: [V4GroupPickPerson]
    let selected: Set<String>
    @Binding var query: String
    var note: String?
    let primaryTitle: String
    /// 底部按钮（添加成员）；建群第一步为顶栏“下一步”，此时为 nil。
    let footerAction: (() -> Void)?
    let nextAction: (() -> Void)?
    var isBusy = false
    var errorMessage: String?
    var footerToggle: (title: String, subtitle: String?, isOn: Binding<Bool>)? = nil
    let onBack: () -> Void
    let onToggle: (String) -> Void
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let shown = V4GroupPickPerson.filter(people, query: query)
        VStack(spacing: 0) {
            V4TopBar(
                "",
                style: .plain,
                leading: { V4BarButton(.back(count: nil), action: onBack) },
                trailing: {
                    if let nextAction {
                        V4BarButton(.text(primaryTitle), action: nextAction)
                            .disabled(selected.isEmpty || isBusy)
                            .accessibilityIdentifier("v4-groups-pick-next")
                    }
                }
            )
            .overlay { V4GroupTitle(title: title, subtitle: subtitle).padding(.horizontal, 96).allowsHitTesting(false) }
            V4GroupPickStrip(
                chips: people.filter { selected.contains($0.userID) }.map { V4GroupPickChip(id: $0.userID, name: $0.title) },
                placeholder: placeholder,
                onRemove: onToggle
            ) { chip in avatars.user(chip.id, chip.name, size: 48) }
            V4SearchField(RedCodeL10n.string("v4_groups_search_people"), text: $query)
                .padding(.horizontal, 16)
                .padding(.vertical, 6)
            V4ContactsScroll {
                if let note {
                    HStack(alignment: .top, spacing: 10) {
                        V4Icon("info", size: .sm).foregroundColor(theme.accent.accent)
                        Text(verbatim: note).font(theme.font(.sm)).foregroundColor(theme.colors.text)
                            .fixedSize(horizontal: false, vertical: true)
                        Spacer(minLength: 0)
                    }
                    .padding(12)
                    .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.accent.accentSoft))
                    .padding(16)
                }
                if let errorMessage { V4GroupErrorText(text: errorMessage).padding(.top, 8) }
                if people.isEmpty {
                    V4EmptyState(icon: "users", title: RedCodeL10n.string("group_no_contacts"), message: RedCodeL10n.string("group_add_friends_before"))
                } else if shown.isEmpty {
                    V4EmptyState(icon: "search", title: RedCodeL10n.string("group_no_matching_contacts"))
                } else {
                    Text(verbatim: RedCodeL10n.format("v4_groups_contacts_count", people.count).uppercased())
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(EdgeInsets(top: 10, leading: 16, bottom: 6, trailing: 16))
                    ForEach(Array(shown.enumerated()), id: \.element.id) { index, person in
                        pickRow(person, separator: index > 0)
                    }
                }
            }
            .background(theme.colors.bg)
            if let footerAction {
                V4GroupFooter {
                    if let toggle = footerToggle {
                        Button { toggle.isOn.wrappedValue.toggle() } label: {
                            HStack(alignment: .top, spacing: 10) {
                                V4Check(isOn: toggle.isOn.wrappedValue)
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(verbatim: toggle.title)
                                        .font(theme.font(.sm))
                                        .foregroundColor(theme.colors.text)
                                    if let subtitle = toggle.subtitle, !subtitle.isEmpty {
                                        Text(verbatim: subtitle)
                                            .font(theme.font(.xs))
                                            .foregroundColor(theme.colors.textSecondary)
                                            .fixedSize(horizontal: false, vertical: true)
                                    }
                                }
                                Spacer(minLength: 0)
                            }
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .disabled(isBusy)
                        .accessibilityIdentifier("v4-groups-pick-toggle")
                        .padding(.bottom, 10)
                    }
                    V4Button(primaryTitle, size: .large, action: footerAction)
                        .disabled(selected.isEmpty || isBusy)
                        .accessibilityIdentifier("v4-groups-pick-submit")
                }
            }
        }
        .background(theme.colors.bg.ignoresSafeArea())
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
    }

    private func pickRow(_ person: V4GroupPickPerson, separator: Bool) -> some View {
        let model = V4GroupMemberRowModel(
            userID: person.userID, title: person.title, originalName: person.originalName, handle: person.handle,
            role: .member, isMuted: false, isSelf: false
        )
        return V4GroupMemberRow(
            model: model, showsTags: false, separator: separator, disabledNote: person.disabledNote,
            action: person.disabledNote == nil ? { onToggle(person.userID) } : nil,
            avatar: { avatars.user(person.userID, person.title, size: 42) },
            lead: { V4Check(isOn: selected.contains(person.userID)) },
            tail: { EmptyView() }
        )
        .background(theme.colors.bg)
    }
}

// MARK: - 建群第二步：群信息

struct V4GroupCreateInfoContent: View {
    @Binding var name: String
    @Binding var description: String
    let photo: Image?
    let members: [V4GroupPickPerson]
    let selfName: String
    let selfID: String
    let isSaving: Bool
    let errorMessage: String?
    let onBack: () -> Void
    let onEditMembers: () -> Void
    let onPickPhoto: (() -> Void)?
    let onCreate: () -> Void
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(
                "",
                style: .plain,
                leading: { V4BarButton(.back(count: nil), action: onBack) },
                trailing: {
                    V4BarButton(.text(RedCodeL10n.string("v4_groups_new_create")), action: onCreate)
                        .disabled(isSaving)
                        .accessibilityIdentifier("v4-groups-create-submit")
                }
            )
            .overlay { V4GroupTitle(title: RedCodeL10n.string("v4_groups_new_info_title")).allowsHitTesting(false) }
            V4ContactsScroll {
                avatarPicker
                V4FormField(
                    label: RedCodeL10n.string("group_name"),
                    placeholder: RedCodeL10n.string("v4_groups_new_name_placeholder"),
                    text: $name,
                    suffix: "\(name.count)/\(V4CreateGroupRules.nameLimit)",
                    hint: RedCodeL10n.string("v4_groups_new_name_hint"),
                    error: errorMessage,
                    identifier: "v4-groups-name"
                )
                .padding(.bottom, 16)
                V4FormField(
                    label: RedCodeL10n.string("v4_groups_new_desc_label"),
                    placeholder: RedCodeL10n.string("v4_groups_new_desc_placeholder"),
                    text: $description,
                    suffix: "\(description.count)/\(V4CreateGroupRules.descriptionLimit)",
                    identifier: "v4-groups-desc"
                )
                HStack {
                    Text(verbatim: RedCodeL10n.format("v4_groups_new_members", members.count + 1).uppercased())
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                    Spacer()
                    Button(RedCodeL10n.string("group_edit"), action: onEditMembers)
                        .font(theme.font(.sm, weight: .semibold))
                        .foregroundColor(theme.accent.accent)
                        .buttonStyle(.plain)
                }
                .padding(EdgeInsets(top: 20, leading: 16, bottom: 6, trailing: 16))
                VStack(spacing: 0) {
                    V4GroupMemberRow(
                        model: V4GroupMemberRowModel(userID: selfID, title: selfName, originalName: nil, handle: nil, role: .owner, isMuted: false, isSelf: false),
                        subtitle: RedCodeL10n.string("v4_groups_new_you_owner"),
                        showsTags: false,
                        action: nil
                    ) { avatars.user(selfID, selfName, size: 42) }
                    ForEach(members) { person in
                        V4GroupMemberRow(
                            model: V4GroupMemberRowModel(
                                userID: person.userID, title: person.title, originalName: person.originalName, handle: person.handle,
                                role: .member, isMuted: false, isSelf: false
                            ),
                            showsTags: false, separator: true, action: nil
                        ) { avatars.user(person.userID, person.title, size: 42) }
                    }
                }
            }
        }
        .background(theme.colors.bg.ignoresSafeArea())
        .onChange(of: name) { value in
            if value.count > V4CreateGroupRules.nameLimit { name = String(value.prefix(V4CreateGroupRules.nameLimit)) }
        }
        .onChange(of: description) { value in
            if value.count > V4CreateGroupRules.descriptionLimit { description = String(value.prefix(V4CreateGroupRules.descriptionLimit)) }
        }
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
    }

    private var avatarPicker: some View {
        Button { onPickPhoto?() } label: {
            ZStack(alignment: .bottomTrailing) {
                Group {
                    if let photo {
                        photo.resizable().scaledToFill()
                    } else {
                        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
                        ZStack {
                            LinearGradient(colors: [theme.accent.accent.opacity(0.75), theme.accent.accent], startPoint: .top, endPoint: .bottom)
                            if trimmed.isEmpty {
                                V4Icon("camera", points: 34).foregroundColor(.white)
                            } else {
                                Text(verbatim: V4Avatar.initials(trimmed)).font(.system(size: 34, weight: .semibold)).foregroundColor(.white)
                            }
                        }
                    }
                }
                .frame(width: 96, height: 96)
                .clipShape(Circle())
                if onPickPhoto != nil {
                    V4Icon("camera", size: .xs)
                        .foregroundColor(.white)
                        .frame(width: 28, height: 28)
                        .background(Circle().fill(theme.accent.accent))
                        .overlay(Circle().stroke(theme.colors.bg, lineWidth: 2))
                }
            }
        }
        .buttonStyle(.plain)
        .disabled(onPickPhoto == nil)
        .frame(maxWidth: .infinity)
        .padding(.vertical, 20)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("group_update_avatar")))
    }
}

// MARK: - 通过链接加群

struct V4GroupJoinContent: View {
    struct Actions {
        var back: () -> Void = {}
        var submitInput: () -> Void = {}
        var primary: () -> Void = {}
        var retry: () -> Void = {}
    }

    /// nil 时不显示输入框（从链接直接进入）。
    var input: Binding<String>?
    let inputInvalid: Bool
    let phase: V4GroupJoinByLinkController.Phase
    let isSubmitting: Bool
    let notice: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("group_join_title"), onBack: actions.back) {
            EmptyView()
        } content: {
            if let input {
                V4FormField(
                    label: RedCodeL10n.string("v4_groups_join_link_label"),
                    placeholder: RedCodeL10n.string("v4_groups_join_link_placeholder"),
                    text: input,
                    hint: RedCodeL10n.string("v4_groups_join_link_hint"),
                    error: inputInvalid ? RedCodeL10n.string("v4_groups_join_link_invalid") : nil,
                    identifier: "v4-groups-join-input",
                    onSubmit: actions.submitInput
                )
                .padding(.top, 8)
                V4Button(RedCodeL10n.string("group_join_lookup"), kind: .ghost, action: actions.submitInput)
                    .padding(.vertical, 12)
                    .accessibilityIdentifier("v4-groups-join-lookup")
            }
            switch phase {
            case .idle:
                EmptyView()
            case .loading:
                loadingCard
            case .failed(let error):
                failure(error)
            case let .ready(preview, state):
                if state.showsRoom, let room = preview.room {
                    card(room)
                }
                V4GroupStatusBanner(
                    tone: state.tone, icon: state.icon,
                    title: RedCodeL10n.string(state.titleKey), text: RedCodeL10n.string(state.textKey)
                )
                .accessibilityIdentifier("v4-groups-join-state-\(String(describing: state))")
                if let notice { V4GroupErrorText(text: notice) }
            }
        } footer: {
            if case let .ready(_, state) = phase {
                V4GroupFooter {
                    V4Button(RedCodeL10n.string(state.buttonKey), size: .large, action: actions.primary)
                        .disabled(state.action == .none || isSubmitting)
                        .accessibilityIdentifier("v4-groups-join-primary")
                }
            }
        }
    }

    private func card(_ room: GroupInviteLinkPreview.Room) -> some View {
        VStack(spacing: 4) {
            avatars.room(room.id ?? room.name, room.name, objectKey: nil, url: room.avatarURL, size: 84)
            Text(verbatim: room.name)
                .font(theme.font(.xl, weight: .semibold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
                .padding(.top, 10)
            Text(verbatim: RedCodeL10n.format("group_member_count", room.memberCount))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 24, leading: 20, bottom: 20, trailing: 20))
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
        .padding(.top, 8)
        .padding(.bottom, 14)
        .accessibilityIdentifier("v4-groups-join-card")
    }

    private var loadingCard: some View {
        VStack(spacing: 10) {
            Circle().fill(theme.colors.text.opacity(0.08)).frame(width: 84, height: 84)
            Capsule().fill(theme.colors.text.opacity(0.08)).frame(width: 170, height: 16)
            Capsule().fill(theme.colors.text.opacity(0.06)).frame(width: 110, height: 10)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 24)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(16)
        .accessibilityIdentifier("v4-groups-join-loading")
    }

    @ViewBuilder
    private func failure(_ error: V4InviteJoinError) -> some View {
        switch error {
        case .notFound:
            V4EmptyState(
                icon: "link", title: RedCodeL10n.string("v4_groups_join_not_found_title"),
                message: RedCodeL10n.string("v4_groups_join_not_found_text"), tone: .error
            )
        case .unsupported:
            V4EmptyState(icon: "link", title: RedCodeL10n.string("v4_groups_join_unsupported"), tone: .error)
        default:
            V4EmptyState(
                icon: "alert", title: RedCodeL10n.string("v4_groups_join_load_failed"), message: error.message,
                actionTitle: RedCodeL10n.string("group_retry"), tone: .error, action: actions.retry
            )
        }
    }
}
