import SwiftUI
import RedCodeNetworking

/// 加群申请（011 T029 v4 重写视图层，原型 `groups.js` `viewRequests`）：待处理 / 已处理分段、申请卡片（申请人、时间、留言）、
/// 同意 / 拒绝、全部同意。群主 / 管理员可审批，其余只读；通过邀请链接提交的待审核申请也在这里（服务端复用 `join_requests`）。
struct GroupJoinRequestsView: View {
    @ObservedObject private var controller: GroupManagementController
    @ObservedObject private var authController: AuthController
    let roomID: String

    @State private var tab: V4GroupRequestsTab = .pending
    @State private var busyIDs: Set<String> = []
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(
        controller: GroupManagementController,
        authController: AuthController,
        roomID: String
    ) {
        _controller = ObservedObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        self.roomID = roomID
    }

    private var policy: GroupPolicy { controller.policy(currentUserID: authController.groupUserID) }

    private var items: [V4GroupRequestItem] {
        controller.joinRequests.map { request in
            V4GroupRequestItem(
                id: request.id,
                applicant: V4GroupMemberRowModel(
                    userID: request.applicantID,
                    title: controller.memberName(request.applicantID),
                    originalName: nil, handle: nil, role: .member, isMuted: false, isSelf: false
                ),
                message: request.message?.groupTrimmedNonEmpty,
                time: groupTimeText(request.createdAt),
                status: request.status
            )
        }
    }

    var body: some View {
        V4GroupRequestsContent(
            items: items,
            tab: $tab,
            joinApprovalRequired: controller.settingsSnapshot?.settings.joinApprovalRequired ?? false,
            busyIDs: policy.canReviewJoinRequests ? busyIDs : Set(controller.joinRequests.map(\.id)),
            errorMessage: controller.errorMessage,
            actions: actions,
            avatars: V4GroupAvatars(
                context: ChatAvatarContext(token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache),
                members: controller.members
            )
        )
        .v4Toast($toast)
        .task {
            if controller.joinRequests.isEmpty, let token = authController.groupToken {
                try? await controller.refreshManagementLists(roomID: roomID, token: token)
            }
        }
    }

    private var actions: V4GroupRequestsContent.Actions {
        var actions = V4GroupRequestsContent.Actions()
        actions.back = { dismiss() }
        actions.approve = { item in Task { await review([item.id], status: .approved) } }
        actions.reject = { item in Task { await review([item.id], status: .rejected) } }
        actions.approveAll = {
            let ids = controller.joinRequests.filter { $0.status == .pending }.map(\.id)
            Task { await review(ids, status: .approved) }
        }
        return actions
    }

    private func review(_ ids: [String], status: JoinRequestStatus) async {
        guard policy.canReviewJoinRequests, let session = authController.session, !ids.isEmpty else { return }
        busyIDs.formUnion(ids)
        defer { busyIDs.subtract(ids) }
        var handled = 0
        for id in ids {
            do {
                try await controller.reviewJoinRequest(
                    roomID: roomID, requestID: id, status: status, reviewMessage: nil, token: session.token
                )
                handled += 1
            } catch {
                // 控制器已记录错误，继续处理其余申请。
            }
        }
        if handled > 0 {
            toast = groupL10n("group_join_request_handled")
            try? await controller.refreshMembers(roomID: roomID, token: session.token, currentUserID: session.user.id)
        }
    }
}
