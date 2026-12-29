import Foundation
@testable import RedCodeFeatures
@testable import RedCodeNetworking

// 批次 E 群组测试替身：完整的 RoomAPIService / GroupExtrasAPIService / MediaAPIService 桩。
// 每个桩是 actor，记录调用并按 `Behavior` 决定成功或失败，供控制器与加群状态机测试复用。

enum GroupStubError: Error, Equatable {
    case boom
}

struct GroupRoomBehavior: Sendable {
    var room = RoomInfo(id: "room-1", name: "Team", roomType: "group", description: "desc", ownerID: "owner")
    var members: [RoomMember] = []
    var settings = GroupSettingsSnapshot(settings: GroupSettingsInfo(roomID: "room-1", maxMembers: 100))
    var admins: [GroupAdmin] = []
    var mutes: [GroupMute] = []
    var rules: [GroupRule] = []
    var requests: [GroupJoinRequest] = []
    var logPages: [[GroupOperationLog]] = []
    var adminsError: Error?
    var mutesError: Error?
    var rulesError: Error?
    var requestsError: Error?
    var logsError: Error?
    var updateRoomError: Error?
    var removeMemberFailures: Set<String> = []
    /// 前 N 次 `listMembers` 抛错（模拟拉人成功后成员重读超时）。
    var listMembersFailures = 0
    var addMembersError: Error?
    var createJoinRequestResult = GroupJoinRequest(id: "jr", roomID: "room-1", applicantID: "me", status: .pending)
    var createJoinRequestError: Error?
}

actor GroupRoomStub: RoomAPIService {
    private(set) var behavior: GroupRoomBehavior
    private(set) var calls: [String] = []
    private(set) var updateRoomArguments: [(name: String?, description: String?)] = []
    private(set) var settingsRequests: [UpdateGroupSettingsRequest] = []
    private(set) var removed: [String] = []
    private(set) var joinMessages: [String?] = []

    init(_ behavior: GroupRoomBehavior = GroupRoomBehavior()) {
        self.behavior = behavior
    }

    func setOwner(_ ownerID: String) {
        let room = behavior.room
        behavior.room = RoomInfo(
            id: room.id, name: room.name, roomType: room.roomType, description: room.description, ownerID: ownerID
        )
        // 服务端转让后角色随之交换。
        behavior.members = behavior.members.map { member in
            if member.userID == ownerID {
                return RoomMember(userID: member.userID, username: member.username, nickname: member.nickname, role: "owner")
            }
            if member.role == "owner" {
                return RoomMember(userID: member.userID, username: member.username, nickname: member.nickname, role: "member")
            }
            return member
        }
    }

    func replaceBehavior(_ behavior: GroupRoomBehavior) { self.behavior = behavior }
    func setRules(_ rules: [GroupRule]) { behavior.rules = rules }
    func setLogsError(_ error: Error?) { behavior.logsError = error }

    func createGroup(name: String, description: String?, memberIDs: [String], token: String) async throws -> RoomInfo {
        calls.append("createGroup")
        return behavior.room
    }

    func listRooms(token: String) async throws -> [RoomInfo] { [behavior.room] }
    func getRoom(roomID: String, token: String) async throws -> RoomInfo { behavior.room }

    func updateRoom(roomID: String, name: String?, description: String?, token: String) async throws -> RoomInfo {
        calls.append("updateRoom")
        updateRoomArguments.append((name, description))
        if let error = behavior.updateRoomError { throw error }
        return RoomInfo(
            id: roomID, name: name ?? behavior.room.name, roomType: "group",
            description: description, ownerID: behavior.room.ownerID
        )
    }

    func dissolveRoom(roomID: String, token: String) async throws {}
    func leaveRoom(roomID: String, token: String) async throws {}
    func listMembers(roomID: String, token: String) async throws -> [RoomMember] {
        calls.append("listMembers")
        if behavior.listMembersFailures > 0 {
            behavior.listMembersFailures -= 1
            throw GroupStubError.boom
        }
        return behavior.members
    }

    func addMembers(roomID: String, userIDs: [String], token: String) async throws -> AddMembersResult {
        calls.append("addMembers")
        if let error = behavior.addMembersError { throw error }
        return AddMembersResult(addedUserIDs: userIDs)
    }

    func removeMember(roomID: String, userID: String, token: String) async throws {
        calls.append("removeMember:\(userID)")
        if behavior.removeMemberFailures.contains(userID) { throw GroupStubError.boom }
        removed.append(userID)
        behavior.members.removeAll { $0.userID == userID }
    }

    func fetchGroupSettings(roomID: String, token: String) async throws -> GroupSettingsSnapshot { behavior.settings }

    func updateGroupSettings(
        roomID: String, request: UpdateGroupSettingsRequest, token: String
    ) async throws -> GroupSettingsSnapshot {
        calls.append("updateGroupSettings")
        settingsRequests.append(request)
        return behavior.settings
    }

    func updateGlobalMute(
        roomID: String, enabled: Bool, reason: String?, durationMinutes: Int?, token: String
    ) async throws -> GroupSettingsSnapshot {
        GroupSettingsSnapshot(settings: GroupSettingsInfo(roomID: roomID, globalMuteEnabled: enabled))
    }

    func updateNotificationSettings(roomID: String, notificationSettings: Int, token: String) async throws {}
    func setRoomPinned(roomID: String, pinned: Bool, token: String) async throws {}

    func listAdmins(roomID: String, token: String) async throws -> [GroupAdmin] {
        if let error = behavior.adminsError { throw error }
        return behavior.admins
    }

    func appointAdmin(roomID: String, userID: String, token: String) async throws -> GroupAdmin {
        GroupAdmin(id: "a-\(userID)", roomID: roomID, adminID: userID, appointedBy: "owner")
    }

    func removeAdmin(roomID: String, adminID: String, token: String) async throws {}

    func listMutes(roomID: String, token: String) async throws -> [GroupMute] {
        if let error = behavior.mutesError { throw error }
        return behavior.mutes
    }

    func muteUser(
        roomID: String, userID: String, reason: String?, muteDurationHours: Int?, token: String
    ) async throws -> GroupMute {
        GroupMute(id: "m-\(userID)", roomID: roomID, userID: userID, mutedBy: "owner")
    }

    func unmuteUser(roomID: String, userID: String, token: String) async throws {}

    func listRules(roomID: String, token: String) async throws -> [GroupRule] {
        calls.append("listRules")
        if let error = behavior.rulesError { throw error }
        return behavior.rules
    }

    func createRule(roomID: String, title: String, content: String, token: String) async throws -> GroupRule {
        GroupRule(id: "new", roomID: roomID, title: title, content: content, creatorID: "owner")
    }

    func updateRule(
        roomID: String, ruleID: String, title: String?, content: String?, isActive: Bool?, token: String
    ) async throws -> GroupRule {
        GroupRule(id: ruleID, roomID: roomID, title: title ?? "t", content: content ?? "c", creatorID: "owner")
    }

    func deleteRule(roomID: String, ruleID: String, token: String) async throws {}

    func listJoinRequests(roomID: String, token: String) async throws -> [GroupJoinRequest] {
        if let error = behavior.requestsError { throw error }
        return behavior.requests
    }

    func createJoinRequest(roomID: String, message: String?, token: String) async throws -> GroupJoinRequest {
        calls.append("createJoinRequest")
        joinMessages.append(message)
        if let error = behavior.createJoinRequestError { throw error }
        return behavior.createJoinRequestResult
    }

    func reviewJoinRequest(
        roomID: String, requestID: String, status: JoinRequestStatus, reviewMessage: String?, token: String
    ) async throws -> GroupJoinRequest {
        GroupJoinRequest(id: requestID, roomID: roomID, applicantID: "x", status: status)
    }

    func listOperationLogs(roomID: String, limit: Int, offset: Int, token: String) async throws -> [GroupOperationLog] {
        calls.append("listOperationLogs:\(offset)")
        if let error = behavior.logsError { throw error }
        let pageIndex = limit > 0 ? offset / limit : 0
        return pageIndex < behavior.logPages.count ? behavior.logPages[pageIndex] : []
    }

    func getGroupDetail(roomID: String, token: String) async throws -> GroupDetailInfo {
        GroupDetailInfo(id: roomID, name: behavior.room.name, ownerID: behavior.room.ownerID ?? "owner")
    }
}

struct GroupExtrasBehavior: Sendable {
    var directory: [GroupDirectoryEntry] = []
    var directoryError: Error?
    var favoriteError: Error?
    var invitations: [GroupInvitation] = []
    var invitationsError: Error?
    var respondError: Error?
    var createInvitationsError: Error?
    /// 非 nil 时覆盖 createInvitations 的返回（审核路径 / skipped）。
    var createInvitationsResult: GroupInvitationsResult?
    var inviteApprovals: [GroupInviteApproval] = []
    var inviteApprovalsError: Error?
    var reviewApprovalError: Error?
    var announcement: GroupAnnouncement?
    var announcementError: Error?
    var updateAnnouncementError: Error?
    var joinStatus: GroupJoinStatus?
    var joinStatusError: Error?
    var joinError: Error?
    var transferError: Error?
    var ruleOrderError: Error?
    var banError: Error?
    var unbanError: Error?
    /// 封禁名单分页：第一页 cursor 为 nil，其后按 `p<index>` 取 `banPages[index]`。
    var banPages: [GroupBanPage] = []
    var listBansError: Error?
    var fetchDelayNanoseconds: UInt64 = 0
}

actor GroupExtrasStub: GroupExtrasAPIService {
    private(set) var behavior: GroupExtrasBehavior
    private(set) var calls: [String] = []
    private(set) var createdInvitationRequests: [(userIDs: [String], message: String?)] = []
    private(set) var savedAnnouncements: [String] = []
    private(set) var ruleOrderWrites: [(ruleID: String, order: Int)] = []

    init(_ behavior: GroupExtrasBehavior = GroupExtrasBehavior()) {
        self.behavior = behavior
    }

    func setInvitationsAfterRespond(_ invitations: [GroupInvitation]) { behavior.invitations = invitations }

    func listGroupDirectory(token: String) async throws -> [GroupDirectoryEntry] {
        calls.append("listGroupDirectory")
        if let error = behavior.directoryError { throw error }
        return behavior.directory
    }

    func setDirectoryFavorite(roomID: String, favorited: Bool, token: String) async throws -> GroupDirectoryFavoriteResult {
        calls.append("favorite:\(roomID):\(favorited)")
        if let error = behavior.favoriteError { throw error }
        return GroupDirectoryFavoriteResult(roomID: roomID, isFavorited: favorited)
    }

    func listReceivedInvitations(status: String?, token: String) async throws -> [GroupInvitation] {
        calls.append("listReceivedInvitations")
        if let error = behavior.invitationsError { throw error }
        return behavior.invitations
    }

    func createInvitations(roomID: String, userIDs: [String], message: String?, token: String) async throws -> GroupInvitationsResult {
        calls.append("createInvitations")
        createdInvitationRequests.append((userIDs, message))
        if let error = behavior.createInvitationsError { throw error }
        if let result = behavior.createInvitationsResult { return result }
        return GroupInvitationsResult(
            invitations: userIDs.map { GroupInvitation(id: "inv-\($0)", roomID: roomID, inviterID: "me", inviteeID: $0) }
        )
    }

    func listInviteApprovals(roomID: String, status: String, token: String) async throws -> [GroupInviteApproval] {
        calls.append("listInviteApprovals:\(status)")
        if let error = behavior.inviteApprovalsError { throw error }
        return status == "all" ? behavior.inviteApprovals : behavior.inviteApprovals.filter { $0.status.rawValue == status }
    }

    func approveInviteApproval(roomID: String, approvalID: String, token: String) async throws -> GroupInviteApprovalReviewResult {
        calls.append("approve:\(approvalID)")
        if let error = behavior.reviewApprovalError { throw error }
        return try applyReview(approvalID: approvalID, status: .approved)
    }

    func rejectInviteApproval(roomID: String, approvalID: String, reason: String?, token: String) async throws -> GroupInviteApprovalReviewResult {
        calls.append("reject:\(approvalID):\(reason ?? "nil")")
        if let error = behavior.reviewApprovalError { throw error }
        return try applyReview(approvalID: approvalID, status: .rejected)
    }

    private func applyReview(approvalID: String, status: GroupInviteApprovalStatus) throws -> GroupInviteApprovalReviewResult {
        guard let current = behavior.inviteApprovals.first(where: { $0.id == approvalID }) else { throw GroupStubError.boom }
        let updated = GroupInviteApproval(
            id: current.id, roomID: current.roomID, inviterID: current.inviterID, inviteeID: current.inviteeID, status: status
        )
        behavior.inviteApprovals = behavior.inviteApprovals.map { $0.id == approvalID ? updated : $0 }
        return GroupInviteApprovalReviewResult(approval: updated)
    }

    func respondToInvitation(roomID: String, invitationID: String, accepted: Bool, token: String) async throws {
        calls.append("respond:\(invitationID):\(accepted)")
        if let error = behavior.respondError { throw error }
        let status: GroupInvitationStatus = accepted ? .accepted : .declined
        behavior.invitations = behavior.invitations.map { $0.id == invitationID ? $0.replacing(status: status) : $0 }
    }

    func fetchAnnouncement(roomID: String, token: String) async throws -> GroupAnnouncement? {
        calls.append("fetchAnnouncement")
        if let error = behavior.announcementError { throw error }
        return behavior.announcement
    }

    func updateAnnouncement(roomID: String, content: String, token: String) async throws -> GroupAnnouncement {
        calls.append("updateAnnouncement")
        savedAnnouncements.append(content)
        if let error = behavior.updateAnnouncementError { throw error }
        let saved = GroupAnnouncement(roomID: roomID, content: content)
        behavior.announcement = saved
        return saved
    }

    func deleteAnnouncement(roomID: String, token: String) async throws {
        calls.append("deleteAnnouncement")
        behavior.announcement = nil
    }

    func fetchJoinStatus(roomID: String, token: String) async throws -> GroupJoinStatus {
        calls.append("fetchJoinStatus:\(roomID)")
        if behavior.fetchDelayNanoseconds > 0 {
            try? await Task.sleep(nanoseconds: behavior.fetchDelayNanoseconds)
        }
        if let error = behavior.joinStatusError { throw error }
        guard let status = behavior.joinStatus else { throw GroupStubError.boom }
        return status
    }

    func joinGroup(roomID: String, token: String) async throws {
        calls.append("joinGroup:\(roomID)")
        if let error = behavior.joinError { throw error }
    }

    func transferOwner(roomID: String, newOwnerID: String, token: String) async throws -> TransferRoomOwnerResult {
        calls.append("transfer:\(newOwnerID)")
        if let error = behavior.transferError { throw error }
        return TransferRoomOwnerResult(roomID: roomID, ownerID: newOwnerID)
    }

    func banUser(roomID: String, userID: String, reason: String?, durationDays: Int?, token: String) async throws {
        calls.append("ban:\(userID)")
        if let error = behavior.banError { throw error }
    }

    func setListBansError(_ error: Error?) { behavior.listBansError = error }

    func listBans(roomID: String, limit: Int?, cursor: String?, token: String) async throws -> GroupBanPage {
        calls.append("listBans:\(cursor ?? "-"):\(limit.map(String.init) ?? "-")")
        if let error = behavior.listBansError { throw error }
        let index = cursor.flatMap { Int($0.dropFirst()) } ?? 0
        return index < behavior.banPages.count ? behavior.banPages[index] : GroupBanPage(bans: [])
    }

    func unbanUser(roomID: String, userID: String, token: String) async throws {
        calls.append("unban:\(userID)")
        if let error = behavior.unbanError { throw error }
    }

    func updateRuleOrder(roomID: String, ruleID: String, orderIndex: Int, token: String) async throws -> GroupRule {
        calls.append("ruleOrder:\(ruleID):\(orderIndex)")
        ruleOrderWrites.append((ruleID, orderIndex))
        if let error = behavior.ruleOrderError { throw error }
        return GroupRule(id: ruleID, roomID: roomID, title: "t", content: "c", creatorID: "owner", orderIndex: orderIndex)
    }
}

actor GroupMediaStub: MediaAPIService {
    private(set) var calls: [String] = []
    var commitSucceeds = true

    func setCommitSucceeds(_ value: Bool) { commitSucceeds = value }

    func requestUserAvatarUpload(metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        throw GroupStubError.boom
    }
    func commitUserAvatarUpload(key: String, token: String) async throws -> MediaCommitResult {
        throw GroupStubError.boom
    }
    func userAvatarDownloadURL(userID: String?, token: String, expiresInSeconds: Int) async throws -> URL? { nil }

    func requestRoomAvatarUpload(roomID: String, metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        calls.append("request:\(metadata.contentType):\(metadata.fileSize)")
        return DirectUploadDescriptor(
            key: "room_avatars/\(roomID)/a.jpg",
            signature: DirectUploadSignature(url: URL(string: "https://upload.example.test/a")!, method: .put)
        )
    }

    func commitRoomAvatarUpload(roomID: String, key: String, token: String) async throws -> MediaCommitResult {
        calls.append("commit:\(key)")
        return MediaCommitResult(success: commitSucceeds, message: commitSucceeds ? "ok" : "rejected")
    }

    func roomAvatarDownloadURL(roomID: String, token: String, expiresInSeconds: Int) async throws -> URL? { nil }

    func requestMessageAttachmentUpload(
        roomID: String, partType: MediaPartType, metadata: MediaUploadMetadata, token: String
    ) async throws -> DirectUploadDescriptor {
        throw GroupStubError.boom
    }
    func commitMessageAttachmentUpload(roomID: String, key: String, metadata: MediaUploadMetadata, token: String) async throws {}
    func messageAttachmentDownloadURL(roomID: String, key: String, token: String, expiresInSeconds: Int) async throws -> URL? { nil }

    func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String?) async throws {
        calls.append("upload:\(data.count)")
    }
    func download(from url: URL) async throws -> Data { Data() }
}
