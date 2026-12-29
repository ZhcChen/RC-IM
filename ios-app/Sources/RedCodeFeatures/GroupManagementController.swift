import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

public struct GroupSummary: Equatable, Identifiable, Sendable {
    public var id: String { roomID }

    public let roomID: String
    public let name: String
    public let ownerID: String?
    public let currentUserRole: String?
    public let memberCount: Int
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let updatedAt: Date

    public init(
        roomID: String,
        name: String,
        ownerID: String? = nil,
        currentUserRole: String? = nil,
        memberCount: Int = 0,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        updatedAt: Date = Date()
    ) {
        self.roomID = roomID
        self.name = name
        self.ownerID = ownerID
        self.currentUserRole = currentUserRole
        self.memberCount = memberCount
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.updatedAt = updatedAt
    }

    public var chatSummary: ChatSummary {
        ChatSummary(
            roomID: roomID,
            displayName: name,
            roomType: .group,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey
        )
    }
}

@MainActor
public final class GroupManagementController: ObservableObject {
    @Published public internal(set) var groups: [GroupSummary] = []
    @Published public internal(set) var currentGroup: GroupSummary?
    @Published public internal(set) var members: [RoomMember] = []
    @Published public internal(set) var settingsSnapshot: GroupSettingsSnapshot?
    @Published public internal(set) var admins: [GroupAdmin] = []
    @Published public internal(set) var mutes: [GroupMute] = []
    @Published public internal(set) var rules: [GroupRule] = []
    @Published public internal(set) var joinRequests: [GroupJoinRequest] = []
    @Published public internal(set) var operationLogs: [GroupOperationLog] = []
    @Published public internal(set) var isLoading = false
    @Published public internal(set) var isSaving = false
    @Published public internal(set) var errorMessage: String?

    // 批次 E 新增：公告 / 目录 / 邀请 / 分区加载状态（写入集中在 GroupManagementController+Extras.swift）。
    @Published public internal(set) var announcement: GroupAnnouncement?
    @Published public internal(set) var roomDescription: String?
    @Published public internal(set) var directoryEntries: [GroupDirectoryEntry] = []
    @Published public internal(set) var receivedInvitations: [GroupInvitation] = []
    @Published public internal(set) var isLoadingDirectory = false
    /// 入群邀请审核记录（当前筛选）与待审核数量（群设置入口徽标）。
    @Published public internal(set) var inviteApprovals: [GroupInviteApproval] = []
    @Published public internal(set) var pendingInviteApprovalCount = 0
    @Published public internal(set) var isLoadingInviteApprovals = false
    @Published public internal(set) var inviteApprovalsError: String?
    @Published public internal(set) var isLoadingInvitations = false
    @Published public internal(set) var invitationsError: String?
    @Published public internal(set) var isUploadingAvatar = false
    @Published public internal(set) var logsHasMore = false
    @Published public internal(set) var isLoadingLogs = false
    @Published public internal(set) var logsError: String?
    /// 分区加载失败信息（admins / mutes / rules / joinRequests / logs / announcement），普通成员无权限的分区只记录不阻塞。
    @Published public internal(set) var sectionErrors: [String: String] = [:]
    /// 操作成功的轻提示（页面用 toast 展示后调用 `clearInfoMessage()`）。
    @Published public internal(set) var infoMessage: String?
    /// 当前账号的好友备注（userID -> 备注），由群设置页从联系人数据同步；为空时成员名退化为昵称/账号。
    @Published public internal(set) var memberRemarks: [String: String] = [:]

    let api: any RoomAPIService
    let extras: (any GroupExtrasAPIService)?
    let mediaAPI: (any MediaAPIService)?
    let avatarCache: AvatarFileCache?
    private let cacheStore: any GroupCacheStore
    let roomEventHandler: any E2eeRoomEventHandling
    static let logsPageSize = 20

    /// - Parameter extras: 公告/目录/邀请/加群/转让接口；缺省时若 `api` 同时实现了该协议（`RoomAPIClient`）则直接复用。
    public init(
        api: any RoomAPIService,
        cacheStore: any GroupCacheStore,
        roomEventHandler: (any E2eeRoomEventHandling)? = nil,
        extras: (any GroupExtrasAPIService)? = nil,
        mediaAPI: (any MediaAPIService)? = nil,
        avatarCache: AvatarFileCache? = nil
    ) {
        self.api = api
        self.extras = extras ?? (api as? any GroupExtrasAPIService)
        self.mediaAPI = mediaAPI
        self.avatarCache = avatarCache
        self.cacheStore = cacheStore
        self.roomEventHandler = roomEventHandler ?? PlaintextE2eeRoomEventHandler.shared
    }

    public func loadCachedGroups() throws {
        groups = try cacheStore.loadGroups().map(GroupSummary.init(cacheDraft:)).sortedForGroups()
    }

    public func refreshGroups(token: String) async throws {
        try await runLoadingOperation {
            let remoteGroups = try await api.listRooms(token: token)
                .filter { $0.roomType.lowercased() == "group" }
                .map { GroupSummary(roomInfo: $0) }
                .sortedForGroups()
            groups = remoteGroups
            try cacheStore.saveGroups(remoteGroups.map(\.cacheDraft))
        }
    }

    /// 建群并给出拉人结果（019 FR-034：直接加入 / 改发邀请 / 被拒绝）；群缓存与 E2EE 建群步骤同 `createGroup`。
    /// 旧服务端（或 API 不支持带结果的建群）时 `invitedUserIDs` / `rejectedUserIDs` 为空、`addedUserIDs` 为全部成员。
    public func createGroupWithOutcome(
        name: String,
        description: String?,
        memberIDs: [String],
        token: String
    ) async throws -> GroupCreationOutcome {
        var outcome: CreateGroupResult?
        let chat = try await performCreateGroup(name: name, description: description, memberIDs: memberIDs, token: token) {
            outcome = $0
        }
        return GroupCreationOutcome(
            chat: chat,
            addedUserIDs: outcome?.addedUserIDs ?? memberIDs,
            invitedUserIDs: outcome?.invitedUserIDs ?? [],
            rejectedUserIDs: outcome?.rejectedUserIDs ?? []
        )
    }

    public func createGroup(
        name: String,
        description: String?,
        memberIDs: [String],
        token: String,
        inviteeName: ((String) -> String)? = nil
    ) async throws -> ChatSummary {
        try await performCreateGroup(name: name, description: description, memberIDs: memberIDs, token: token) { [weak self] result in
            self?.infoMessage = GroupInviteOutcome.message(for: result, name: inviteeName ?? { $0 })
        }
    }

    private func performCreateGroup(
        name: String,
        description: String?,
        memberIDs: [String],
        token: String,
        onResult: (CreateGroupResult) -> Void
    ) async throws -> ChatSummary {
        try await runSavingOperation {
            let room: RoomInfo
            var memberCount = memberIDs.count + 1
            if let creator = api as? any GroupCreationAPIService {
                // 019 FR-034：对方隐私不允许直接拉入时改发群邀请，拉黑的人被拒绝；结果给出提示。
                let result = try await creator.createGroupWithResult(
                    name: name, description: description, memberIDs: memberIDs, token: token
                )
                room = result.room
                memberCount = result.addedUserIDs.count + 1
                onResult(result)
            } else {
                room = try await api.createGroup(
                    name: name,
                    description: description,
                    memberIDs: memberIDs,
                    token: token
                )
            }
            let group = GroupSummary(roomInfo: room, memberCount: memberCount)
            currentGroup = group
            groups = ([group] + groups.filter { $0.roomID != group.roomID }).sortedForGroups()
            try cacheStore.upsert(group.cacheDraft)
            try await roomEventHandler.reconcile(roomID: group.roomID)
            return group.chatSummary
        }
    }

    public func loadGroupBundle(roomID: String, token: String, currentUserID: String) async throws {
        try await runLoadingOperation {
            async let roomTask = api.getRoom(roomID: roomID, token: token)
            async let membersTask = api.listMembers(roomID: roomID, token: token)
            async let settingsTask = api.fetchGroupSettings(roomID: roomID, token: token)
            let (room, roomMembers, settings) = try await (roomTask, membersTask, settingsTask)
            let currentRole = roomMembers.first { $0.userID == currentUserID }?.role
            let group = GroupSummary(roomInfo: room, currentUserRole: currentRole, memberCount: roomMembers.count)

            currentGroup = group
            roomDescription = room.description
            members = roomMembers.sortedForMembers(ownerID: room.ownerID)
            settingsSnapshot = settings
            groups = ([group] + groups.filter { $0.roomID != group.roomID }).sortedForGroups()
            try cacheStore.upsert(group.cacheDraft)
        }
    }

    /// 重读成员，并按成员角色同步群主（`ownerID`）与管理员列表（`admins`）：群主转让、任免管理员后
    /// `GroupPolicy` 依赖的三处（`ownerID`、`adminIDs`、本人角色）一起更新，不会出现“已转出仍按群主显示”（011 T045）。
    public func refreshMembers(roomID: String, token: String, currentUserID: String? = nil) async throws {
        do {
            let roomMembers = try await api.listMembers(roomID: roomID, token: token)
            let ownerID = roomMembers.first(where: { $0.role == "owner" })?.userID ?? currentGroup?.ownerID
            members = roomMembers.sortedForMembers(ownerID: ownerID)
            if let group = currentGroup, group.roomID == roomID {
                // 传了本人 ID 却不在成员里（已被移出）时角色置空，不再沿用旧的群主 / 管理员角色（审查 L4）。
                let role: String? = currentUserID.map { id in
                    roomMembers.first(where: { $0.userID == id })?.role
                } ?? group.currentUserRole
                currentGroup = group.replacing(
                    ownerID: ownerID,
                    currentUserRole: role,
                    memberCount: roomMembers.count
                )
            }
            await syncAdmins(roomID: roomID, token: token, members: roomMembers)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 管理员列表与成员角色对齐：被撤销 / 转为群主 / 移出的立即去掉；新任管理员不在列表里时尽力重读 `listAdmins`
    /// （普通成员可能无权限，失败时只保留去掉后的结果，权限判定仍以成员角色为准）。
    private func syncAdmins(roomID: String, token: String, members roomMembers: [RoomMember]) async {
        let memberAdminIDs = Set(roomMembers.filter { $0.role == "admin" }.map(\.userID))
        admins = admins.filter { memberAdminIDs.contains($0.adminID) }
        guard !memberAdminIDs.subtracting(admins.map(\.adminID)).isEmpty,
              let reloaded = try? await api.listAdmins(roomID: roomID, token: token) else { return }
        admins = reloaded.filter { memberAdminIDs.contains($0.adminID) }
    }

    /// 群资料 / 群设置 / 公告变更（`room_updated`、`group_settings_updated`、`group_announcement_updated`）后静默重读，
    /// 不切换加载态（打开中的群资料页不闪加载）；本人角色与成员数沿用当前值，成员变化另走 `refreshMembers`。
    public func refreshGroupInfo(roomID: String, token: String, includesAnnouncement: Bool) async throws {
        async let roomTask = api.getRoom(roomID: roomID, token: token)
        async let settingsTask = Self.capture { [api] in try await api.fetchGroupSettings(roomID: roomID, token: token) }
        let room = try await roomTask
        let settings = await settingsTask
        let previous = currentGroup?.roomID == roomID ? currentGroup : nil
        let group = GroupSummary(
            roomInfo: room,
            currentUserRole: previous?.currentUserRole,
            memberCount: previous?.memberCount ?? members.count
        )
        currentGroup = group
        roomDescription = room.description
        if case .success(let snapshot) = settings { settingsSnapshot = snapshot }
        groups = ([group] + groups.filter { $0.roomID != roomID }).sortedForGroups()
        try? cacheStore.upsert(group.cacheDraft)
        if includesAnnouncement {
            await loadAnnouncement(roomID: roomID, token: token)
        }
    }

    public func renameGroup(roomID: String, name: String, description: String?, token: String) async throws -> ChatSummary {
        let previousGroup = currentGroup
        return try await runSavingOperation {
            let room = try await api.updateRoom(roomID: roomID, name: name, description: description, token: token)
            let group = GroupSummary(
                roomInfo: room,
                currentUserRole: currentGroup?.currentUserRole,
                memberCount: members.count
            )
            currentGroup = group
            groups = ([group] + groups.filter { $0.roomID != roomID }).sortedForGroups()
            try cacheStore.upsert(group.cacheDraft)
            return group.chatSummary
        } onError: {
            self.currentGroup = previousGroup
        }
    }

    /// 直接拉人。服务端 `members/add` 成功即返回结果（已加入 / 已邀请 / 无法添加 / 跳过），
    /// 之后的成员重读与 E2EE 对账失败只记录并在后台重试一次，不把整次操作报成失败（审查 M4）。
    public func addMembers(roomID: String, userIDs: [String], token: String, currentUserID: String) async throws -> AddMembersResult {
        let result = try await runSavingOperation {
            try await api.addMembers(roomID: roomID, userIDs: userIDs, token: token)
        }
        await followUpMembershipChange(roomID: roomID, token: token, currentUserID: currentUserID)
        return result
    }

    /// 后台重试的等待时间（测试可调小）。
    var membershipFollowUpRetryDelayNanoseconds: UInt64 = 2_000_000_000
    /// 最近一次后台重试任务（测试等待用）。
    private(set) var membershipFollowUpRetryTask: Task<Void, Never>?

    /// 成员变更成功后的成员重读 + E2EE 对账：失败不抛出、不留错误条，记录日志后在后台重试一次。
    private func followUpMembershipChange(roomID: String, token: String, currentUserID: String) async {
        let previousError = errorMessage
        if await attemptMembershipFollowUp(roomID: roomID, token: token, currentUserID: currentUserID) { return }
        // 操作本身已成功：不保留重读失败写入的错误文案。
        errorMessage = previousError
        let delay = membershipFollowUpRetryDelayNanoseconds
        membershipFollowUpRetryTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: delay)
            guard let self, !Task.isCancelled else { return }
            let before = self.errorMessage
            if await !self.attemptMembershipFollowUp(roomID: roomID, token: token, currentUserID: currentUserID) {
                self.errorMessage = before
            }
        }
    }

    private func attemptMembershipFollowUp(roomID: String, token: String, currentUserID: String) async -> Bool {
        do {
            try await refreshMembers(roomID: roomID, token: token, currentUserID: currentUserID)
            try await roomEventHandler.reconcile(roomID: roomID)
            return true
        } catch {
            AppLog.warn("groups", "member follow-up refresh failed room=\(LogFormat.id(roomID))", error: error)
            return false
        }
    }

    public func removeMember(roomID: String, userID: String, token: String, currentUserID: String) async throws {
        try await runSavingOperation {
            try await api.removeMember(roomID: roomID, userID: userID, token: token)
            members = members.filter { $0.userID != userID }
            try await refreshMembers(roomID: roomID, token: token, currentUserID: currentUserID)
            try await roomEventHandler.reconcile(roomID: roomID)
        }
    }

    public func updateNotificationSettings(roomID: String, isMuted: Bool, token: String) async throws {
        try await runSavingOperation {
            try await api.updateNotificationSettings(roomID: roomID, notificationSettings: isMuted ? 2 : 0, token: token)
        }
    }

    public func setRoomPinned(roomID: String, pinned: Bool, token: String) async throws {
        try await runSavingOperation {
            try await api.setRoomPinned(roomID: roomID, pinned: pinned, token: token)
        }
    }

    public func leaveGroup(roomID: String, token: String) async throws {
        try await runSavingOperation {
            try await api.leaveRoom(roomID: roomID, token: token)
            currentGroup = nil
            members = []
            groups = groups.filter { $0.roomID != roomID }
            try cacheStore.remove(roomID: roomID)
        }
    }

    public func dissolveGroup(roomID: String, token: String) async throws {
        try await runSavingOperation {
            try await api.dissolveRoom(roomID: roomID, token: token)
            currentGroup = nil
            members = []
            groups = groups.filter { $0.roomID != roomID }
            try cacheStore.remove(roomID: roomID)
        }
    }

    /// 分区独立加载：普通成员对部分分区（管理员/申请/日志）可能没有权限，失败只记入 `sectionErrors`，
    /// 全部分区都失败时才视为整体失败并抛出。
    public func refreshManagementLists(roomID: String, token: String) async throws {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        let api = self.api
        async let adminsTask = Self.capture { try await api.listAdmins(roomID: roomID, token: token) }
        async let mutesTask = Self.capture { try await api.listMutes(roomID: roomID, token: token) }
        async let rulesTask = Self.capture { try await api.listRules(roomID: roomID, token: token) }
        async let requestsTask = Self.capture { try await api.listJoinRequests(roomID: roomID, token: token) }
        async let logsTask = Self.capture {
            try await api.listOperationLogs(roomID: roomID, limit: Self.logsPageSize, offset: 0, token: token)
        }
        let (adminsResult, mutesResult, rulesResult, requestsResult, logsResult) = await (
            adminsTask, mutesTask, rulesTask, requestsTask, logsTask
        )
        var errors: [String: String] = [:]
        var firstError: Error?
        func apply<T>(_ result: Result<T, Error>, _ key: String, _ assign: (T) -> Void) {
            switch result {
            case .success(let value):
                assign(value)
            case .failure(let error):
                errors[key] = RedCodeUserText.message(for: error)
                firstError = firstError ?? error
            }
        }
        apply(adminsResult, "admins") { admins = $0 }
        apply(mutesResult, "mutes") { mutes = $0 }
        apply(rulesResult, "rules") { rules = $0.sortedForRules() }
        apply(requestsResult, "joinRequests") { joinRequests = $0 }
        apply(logsResult, "logs") {
            operationLogs = $0
            logsHasMore = $0.count >= Self.logsPageSize
            logsError = nil
        }
        sectionErrors = errors
        if errors.count == 5, let firstError {
            errorMessage = RedCodeUserText.message(for: firstError)
            throw firstError
        }
    }

    nonisolated private static func capture<T: Sendable>(_ work: @Sendable () async throws -> T) async -> Result<T, Error> {
        do { return .success(try await work()) } catch { return .failure(error) }
    }

    /// 以当前已加载数据构造权限判定（群主/管理员/成员可见的操作集）。
    public func policy(currentUserID: String) -> GroupPolicy {
        GroupPolicy(
            currentUserID: currentUserID,
            ownerID: currentGroup?.ownerID,
            adminIDs: Set(admins.map(\.adminID)),
            memberRole: currentGroup?.currentUserRole ?? members.first { $0.userID == currentUserID }?.role,
            memberCanInvite: settingsSnapshot?.settings.memberCanInvite ?? false,
            memberCanPinMessages: settingsSnapshot?.settings.memberCanPinMessages ?? false,
            memberCanCreatePolls: settingsSnapshot?.settings.memberCanCreatePolls ?? false,
            memberCanContactAdmins: settingsSnapshot?.settings.memberCanContactAdmins ?? false
        )
    }

    public func appointAdmin(roomID: String, userID: String, token: String) async throws {
        try await runSavingOperation {
            let admin = try await api.appointAdmin(roomID: roomID, userID: userID, token: token)
            admins = ([admin] + admins.filter { $0.adminID != userID })
        }
    }

    public func removeAdmin(roomID: String, adminID: String, token: String) async throws {
        try await runSavingOperation {
            try await api.removeAdmin(roomID: roomID, adminID: adminID, token: token)
            admins = admins.filter { $0.adminID != adminID }
        }
    }

    public func muteUser(roomID: String, userID: String, reason: String?, hours: Int?, token: String) async throws {
        try await runSavingOperation {
            let mute = try await api.muteUser(
                roomID: roomID,
                userID: userID,
                reason: reason,
                muteDurationHours: hours,
                token: token
            )
            mutes = ([mute] + mutes.filter { $0.userID != userID })
        }
    }

    public func unmuteUser(roomID: String, userID: String, token: String) async throws {
        try await runSavingOperation {
            try await api.unmuteUser(roomID: roomID, userID: userID, token: token)
            mutes = mutes.filter { $0.userID != userID }
        }
    }

    public func updateGlobalMute(roomID: String, enabled: Bool, reason: String?, token: String) async throws {
        try await runSavingOperation {
            settingsSnapshot = try await api.updateGlobalMute(
                roomID: roomID,
                enabled: enabled,
                reason: reason,
                durationMinutes: nil,
                token: token
            )
        }
    }

    public func createRule(roomID: String, title: String, content: String, token: String) async throws {
        try await runSavingOperation {
            let rule = try await api.createRule(roomID: roomID, title: title, content: content, token: token)
            rules = ([rule] + rules.filter { $0.id != rule.id }).sortedForRules()
        }
    }

    public func updateRule(roomID: String, ruleID: String, title: String?, content: String?, isActive: Bool?, token: String) async throws {
        try await runSavingOperation {
            let rule = try await api.updateRule(
                roomID: roomID,
                ruleID: ruleID,
                title: title,
                content: content,
                isActive: isActive,
                token: token
            )
            rules = ([rule] + rules.filter { $0.id != ruleID }).sortedForRules()
        }
    }

    public func deleteRule(roomID: String, ruleID: String, token: String) async throws {
        try await runSavingOperation {
            try await api.deleteRule(roomID: roomID, ruleID: ruleID, token: token)
            rules = rules.filter { $0.id != ruleID }
        }
    }

    public func reviewJoinRequest(
        roomID: String,
        requestID: String,
        status: JoinRequestStatus,
        reviewMessage: String?,
        token: String
    ) async throws {
        try await runSavingOperation {
            let request = try await api.reviewJoinRequest(
                roomID: roomID,
                requestID: requestID,
                status: status,
                reviewMessage: reviewMessage,
                token: token
            )
            joinRequests = ([request] + joinRequests.filter { $0.id != requestID })
        }
    }

    public func canManage(currentUserID: String) -> Bool {
        policy(currentUserID: currentUserID).canManage
    }

    public func isOwner(currentUserID: String) -> Bool {
        currentGroup?.ownerID == currentUserID
            || members.first(where: { $0.userID == currentUserID })?.role == "owner"
    }

    /// 服务端已移出某成员（封禁等）：本地先去掉该成员，群成员数同步减一，随后的重读会以服务端结果为准。
    func dropMemberLocally(roomID: String, userID: String) {
        guard members.contains(where: { $0.userID == userID }) else { return }
        members = members.filter { $0.userID != userID }
        if let group = currentGroup, group.roomID == roomID {
            currentGroup = group.replacing(
                ownerID: group.ownerID,
                currentUserRole: group.currentUserRole,
                memberCount: max(0, group.memberCount - 1)
            )
        }
    }

    func runLoadingOperation(_ operation: () async throws -> Void) async throws {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        do {
            try await operation()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    func runSavingOperation<T>(
        _ operation: () async throws -> T,
        onError: (() -> Void)? = nil
    ) async throws -> T {
        isSaving = true
        errorMessage = nil
        defer { isSaving = false }

        do {
            return try await operation()
        } catch {
            onError?()
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }
}

private extension GroupSummary {
    init(roomInfo: RoomInfo, currentUserRole: String? = nil, memberCount: Int = 0) {
        self.init(
            roomID: roomInfo.id,
            name: roomInfo.name,
            ownerID: roomInfo.ownerID,
            currentUserRole: currentUserRole,
            memberCount: memberCount,
            avatarURL: roomInfo.avatarURL,
            avatarObjectKey: roomInfo.avatarObjectKey,
            updatedAt: roomInfo.updatedAt ?? Date()
        )
    }

    init(cacheDraft draft: RedCodeGroupDraft) {
        self.init(
            roomID: draft.roomID,
            name: draft.name,
            ownerID: draft.ownerID,
            currentUserRole: draft.currentUserRole,
            memberCount: draft.memberCount,
            avatarURL: draft.avatarURL,
            avatarObjectKey: draft.avatarObjectKey,
            updatedAt: draft.updatedAt
        )
    }

    var cacheDraft: RedCodeGroupDraft {
        RedCodeGroupDraft(
            roomID: roomID,
            name: name,
            ownerID: ownerID,
            currentUserRole: currentUserRole,
            memberCount: memberCount,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            updatedAt: updatedAt
        )
    }

    func replacing(ownerID: String?, currentUserRole: String?, memberCount: Int) -> GroupSummary {
        GroupSummary(
            roomID: roomID,
            name: name,
            ownerID: ownerID,
            currentUserRole: currentUserRole,
            memberCount: memberCount,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            updatedAt: Date()
        )
    }
}

private extension Array where Element == GroupSummary {
    func sortedForGroups() -> [GroupSummary] {
        sorted { $0.updatedAt > $1.updatedAt }
    }
}

private extension Array where Element == RoomMember {
    func sortedForMembers(ownerID: String?) -> [RoomMember] {
        sorted { lhs, rhs in
            if lhs.userID == ownerID { return true }
            if rhs.userID == ownerID { return false }
            if lhs.role != rhs.role {
                return roleRank(lhs.role) < roleRank(rhs.role)
            }
            return lhs.displayName.localizedCaseInsensitiveCompare(rhs.displayName) == .orderedAscending
        }
    }

    private func roleRank(_ role: String) -> Int {
        switch role {
        case "owner":
            0
        case "admin":
            1
        default:
            2
        }
    }
}

extension Array where Element == GroupRule {
    func sortedForRules() -> [GroupRule] {
        sorted { lhs, rhs in
            if lhs.orderIndex != rhs.orderIndex {
                return lhs.orderIndex < rhs.orderIndex
            }
            return lhs.title.localizedCaseInsensitiveCompare(rhs.title) == .orderedAscending
        }
    }
}

/// 建群结果：会话与拉人结果（019 FR-034）。
public struct GroupCreationOutcome: Equatable, Sendable {
    public let chat: ChatSummary
    public let addedUserIDs: [String]
    public let invitedUserIDs: [String]
    public let rejectedUserIDs: [String]

    public init(chat: ChatSummary, addedUserIDs: [String], invitedUserIDs: [String], rejectedUserIDs: [String]) {
        self.chat = chat
        self.addedUserIDs = addedUserIDs
        self.invitedUserIDs = invitedUserIDs
        self.rejectedUserIDs = rejectedUserIDs
    }

    /// 提示文案（有改发邀请或被拒绝时）。
    public func message(name: (String) -> String) -> String? {
        GroupInviteOutcome.message(invited: invitedUserIDs, rejected: rejectedUserIDs, name: name)
    }
}
