import SwiftUI
import RedCodeCore
import RedCodeNetworking

/// 添加成员（011 T029 v4 重写视图层，原型 `groups.js` `viewAdd`）：已选成员条、搜索、联系人多选（已在群中的置灰），
/// 底部“添加（N）/ 提交邀请（N）”。群主 / 管理员直接拉人（共享 `addMembers`，`POST /rooms/{id}/members/add`，
/// 服务端按拉群隐私分为已加入 / 改发邀请 / 无法添加，019 FR-034，与 macOS T097、Android 一致）；
/// 普通成员（群设置允许成员邀请时）仍走群邀请（对方接受后入群；开启“成员邀请需审批”时先由管理员审批），
/// 因为服务端 `/members/add` 只允许群主 / 管理员。没有邀请权限时显示不可用说明。
struct AddGroupMembersView: View {
    @ObservedObject private var controller: GroupManagementController
    @ObservedObject private var authController: AuthController
    @ObservedObject private var contactsController: ContactsController
    let roomID: String

    @State private var selectedIDs: Set<String> = []
    @State private var search = ""
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(
        controller: GroupManagementController,
        authController: AuthController,
        contactsController: ContactsController,
        roomID: String
    ) {
        _controller = ObservedObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.roomID = roomID
    }

    private var policy: GroupPolicy { controller.policy(currentUserID: authController.groupUserID) }

    private var mode: AddGroupMembersMode {
        AddGroupMembersMode(
            canManage: policy.canManage,
            inviteRequiresApproval: controller.settingsSnapshot?.settings.inviteRequiresApproval ?? false
        )
    }

    /// 需要审批：普通成员邀请且群开启了“成员邀请需管理员审批”。
    private var needsApproval: Bool { mode == .invite(needsApproval: true) }

    /// 联系人按“可选在前、已在群中在后”排列。
    private var people: [V4GroupPickPerson] {
        let memberIDs = Set(controller.members.map(\.userID))
        return contactsController.contacts
            .map { contact in
                V4GroupPickPerson(
                    contact: contact,
                    disabledNote: memberIDs.contains(contact.userID) ? RedCodeL10n.string("v4_groups_already_member") : nil
                )
            }
            .sorted { lhs, rhs in
                if (lhs.disabledNote == nil) != (rhs.disabledNote == nil) { return lhs.disabledNote == nil }
                return lhs.title.localizedStandardCompare(rhs.title) == .orderedAscending
            }
    }

    var body: some View {
        Group {
            if policy.canInvite {
                V4GroupPickContent(
                    title: RedCodeL10n.string("v4_groups_add_members"),
                    subtitle: RedCodeL10n.format("group_selected_count", selectedIDs.count),
                    placeholder: RedCodeL10n.string("v4_groups_pick_add_placeholder"),
                    people: people,
                    selected: selectedIDs,
                    query: $search,
                    note: needsApproval ? RedCodeL10n.string("v4_groups_add_needs_approval") : nil,
                    primaryTitle: RedCodeL10n.format(mode.primaryTitleKey, selectedIDs.count),
                    footerAction: { Task { await submit() } },
                    nextAction: nil,
                    isBusy: controller.isSaving,
                    errorMessage: controller.errorMessage,
                    onBack: { dismiss() },
                    onToggle: { id in
                        if selectedIDs.contains(id) { selectedIDs.remove(id) } else { selectedIDs.insert(id) }
                    },
                    avatars: V4GroupAvatars(
                        context: ChatAvatarContext(token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache),
                        contacts: contactsController.contacts
                    )
                )
            } else {
                V4GroupPage(title: RedCodeL10n.string("v4_groups_add_members"), onBack: { dismiss() }) {
                    EmptyView()
                } content: {
                    V4EmptyState(
                        icon: "lock", title: RedCodeL10n.string("group_invite_unavailable"),
                        message: RedCodeL10n.string("group_invite_disabled"), tone: .error
                    )
                }
            }
        }
        .v4Toast($toast)
        .task {
            if let token = authController.groupToken {
                try? await contactsController.refreshContacts(token: token)
            }
            if controller.members.isEmpty {
                await groupReload(controller: controller, authController: authController, roomID: roomID)
            }
        }
    }

    private func submit() async {
        guard let token = authController.groupToken, !selectedIDs.isEmpty else { return }
        let userIDs = Array(selectedIDs)
        do {
            switch mode {
            case .add:
                let result = try await controller.addMembers(
                    roomID: roomID, userIDs: userIDs, token: token, currentUserID: authController.groupUserID
                )
                AppLog.info("groups", "members added room=\(roomID.prefix(8)) added=\(result.addedUserIDs.count) " +
                    "invited=\(result.invitedUserIDs.count) rejected=\(result.rejectedUserIDs.count) skipped=\(result.skippedUserIDs.count)")
                toast = AddGroupMembersMode.outcomeMessage(for: result, contacts: contactsController.contacts)
            case .invite:
                _ = try await controller.createInvitations(roomID: roomID, userIDs: userIDs, message: nil, token: token)
                toast = controller.infoMessage
            }
            selectedIDs = []
            controller.clearInfoMessage()
        } catch {
            // 控制器已记录错误。
        }
    }
}

/// 添加成员页的提交方式：群主 / 管理员直接添加；普通成员发群邀请（可能需要管理员审批）。
enum AddGroupMembersMode: Equatable {
    case add
    case invite(needsApproval: Bool)

    init(canManage: Bool, inviteRequiresApproval: Bool) {
        self = canManage ? .add : .invite(needsApproval: inviteRequiresApproval)
    }

    /// 底部主按钮：“添加（N）” / “提交邀请（N）”（与 macOS `GroupsManagePages` 一致）。
    var primaryTitleKey: String {
        switch self {
        case .add: "v4_groups_submit_add_count"
        case .invite: "v4_groups_submit_invite_count"
        }
    }

    /// 直接添加的结果提示：“X 已加入群聊 / 已向 X 发送群邀请 / X 因隐私设置无法添加”逐类一行；
    /// 名字按备注 > 昵称 > 账号，不在好友列表时用 ID；全部被跳过（已是成员，例如上一次已成功但页面没收到结果）时
    /// 提示“对方已在群内，已跳过”，不再无反馈（审查 M4）；结果完全为空时为 nil。
    static func outcomeMessage(for result: AddMembersResult, contacts: [ContactSummary]) -> String? {
        if let message = GroupInviteOutcome.addMembersMessage(for: result, name: { id in
            contacts.first { $0.userID == id }?.displayName ?? id
        }) {
            return message
        }
        return result.skippedUserIDs.isEmpty ? nil : RedCodeL10n.string("group_invite_skip_already_member")
    }
}
