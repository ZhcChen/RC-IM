import Foundation
import RedCodeNetworking
import RedCodeStorage

public enum GroupFeatureError: Error, Equatable, LocalizedError, Sendable {
    /// 当前依赖未提供扩展接口（例如预览/测试里只注入了 `RoomAPIService`）。
    case extrasUnavailable
    case emptyAnnouncement
    case noSelection
    case invalidMaxMembers
    case avatarUploadUnavailable
    case avatarUploadRejected(String)
    case rejectReasonTooLong

    public var errorDescription: String? {
        switch self {
        case .extrasUnavailable:
            return RedCodeL10n.string("group_feature_unavailable")
        case .emptyAnnouncement:
            return RedCodeL10n.string("group_announcement_empty_error")
        case .noSelection:
            return RedCodeL10n.string("group_select_at_least_one")
        case .invalidMaxMembers:
            return RedCodeL10n.string("group_max_members_hint")
        case .avatarUploadUnavailable:
            return RedCodeL10n.string("group_feature_unavailable")
        case .avatarUploadRejected(let message):
            return message
        case .rejectReasonTooLong:
            return RedCodeL10n.string("group_reject_reason_too_long")
        }
    }
}

/// 批量移除的结果：服务端逐个移除，部分失败时已成功的保持生效。
public struct GroupBatchRemoveResult: Equatable, Sendable {
    public let removedUserIDs: [String]
    public let failedUserIDs: [String]
}

extension GroupManagementController {
    private func requireExtras() throws -> any GroupExtrasAPIService {
        guard let extras else { throw GroupFeatureError.extrasUnavailable }
        return extras
    }

    public func clearInfoMessage() {
        infoMessage = nil
    }

    public func clearError() {
        errorMessage = nil
    }

    // MARK: - 群目录（我的群 + 收藏）

    public func refreshDirectory(token: String) async {
        guard let extras else { return }
        isLoadingDirectory = true
        defer { isLoadingDirectory = false }
        do {
            directoryEntries = try await extras.listGroupDirectory(token: token)
            errorMessage = nil
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 群目录展示列表：目录条目与本地缓存群合并（目录优先），目录不可用时回退本地群；
    /// 收藏的群排在前面（Android GroupDirectory）。
    public func directoryGroups() -> (favorites: [GroupDirectoryEntry], others: [GroupDirectoryEntry]) {
        let merged: [GroupDirectoryEntry]
        if directoryEntries.isEmpty {
            merged = groups.map {
                GroupDirectoryEntry(
                    roomID: $0.roomID, name: $0.name, avatarURL: $0.avatarURL,
                    avatarObjectKey: $0.avatarObjectKey, memberCount: $0.memberCount
                )
            }
        } else {
            merged = directoryEntries
        }
        return (merged.filter(\.isFavorited), merged.filter { !$0.isFavorited })
    }

    public func isFavorite(roomID: String) -> Bool {
        directoryEntries.first { $0.roomID == roomID }?.isFavorited == true
    }

    /// 收藏/取消收藏，成功后以服务端返回为准刷新本地条目。
    public func toggleFavorite(roomID: String, token: String) async throws {
        let extras = try requireExtras()
        let target = !isFavorite(roomID: roomID)
        try await runSavingOperation {
            let result = try await extras.setDirectoryFavorite(roomID: roomID, favorited: target, token: token)
            if directoryEntries.contains(where: { $0.roomID == roomID }) {
                directoryEntries = directoryEntries.map {
                    $0.roomID == roomID ? $0.replacing(isFavorited: result.isFavorited) : $0
                }
            } else {
                directoryEntries = (try? await extras.listGroupDirectory(token: token)) ?? directoryEntries
            }
        }
    }

    // MARK: - 群邀请

    public func refreshInvitations(token: String) async {
        guard let extras else { return }
        isLoadingInvitations = true
        invitationsError = nil
        defer { isLoadingInvitations = false }
        do {
            receivedInvitations = try await extras.listReceivedInvitations(status: nil, token: token)
        } catch {
            invitationsError = RedCodeUserText.message(for: error)
        }
    }

    public func pendingInvitationCount() -> Int {
        receivedInvitations.filter { $0.status == .pending }.count
    }

    /// 接受/拒绝邀请。仅 pending 可操作；成功后本地立即改状态，再刷新列表与群列表（接受后新群出现在我的群里）。
    @discardableResult
    public func respondToInvitation(_ invitation: GroupInvitation, accepted: Bool, token: String) async throws -> GroupInvitation {
        let extras = try requireExtras()
        let current = receivedInvitations.first { $0.id == invitation.id } ?? invitation
        guard current.status == .pending else { return current }
        return try await runSavingOperation {
            try await extras.respondToInvitation(
                roomID: current.roomID, invitationID: current.id, accepted: accepted, token: token
            )
            let updated = current.replacing(status: accepted ? .accepted : .declined)
            receivedInvitations = receivedInvitations.map { $0.id == current.id ? updated : $0 }
            if accepted {
                try? await roomsRefreshAfterJoin(token: token)
            }
            await refreshInvitations(token: token)
            return updated
        }
    }

    private func roomsRefreshAfterJoin(token: String) async throws {
        try await refreshGroups(token: token)
        await refreshDirectory(token: token)
    }

    /// 创建群邀请（群设置「添加成员」）。服务端会按规则校验是否允许邀请。
    @discardableResult
    public func createInvitations(
        roomID: String,
        userIDs: [String],
        message: String?,
        token: String
    ) async throws -> GroupInvitationsResult {
        let extras = try requireExtras()
        var seenIDs = Set<String>()
        let ids = userIDs.filter { !$0.isEmpty && seenIDs.insert($0).inserted }
        guard !ids.isEmpty else { throw GroupFeatureError.noSelection }
        return try await runSavingOperation {
            let created = try await extras.createInvitations(
                roomID: roomID, userIDs: ids, message: message?.groupTrimmedNonEmpty, token: token
            )
            infoMessage = GroupPresentation.inviteResultMessages(created).joined(separator: "\n")
            return created
        }
    }

    // MARK: - 入群邀请审核

    /// 拉取审核记录（status：pending | approved | rejected | all）并同步待审核数量。
    /// 失败只记录 `inviteApprovalsError`，不清空已有列表。
    public func refreshInviteApprovals(roomID: String, status: String = "pending", token: String) async {
        guard let extras else { return }
        isLoadingInviteApprovals = true
        inviteApprovalsError = nil
        defer { isLoadingInviteApprovals = false }
        do {
            let approvals = try await extras.listInviteApprovals(roomID: roomID, status: status, token: token)
            inviteApprovals = approvals
            switch status {
            case "pending": pendingInviteApprovalCount = approvals.count
            case "all": pendingInviteApprovalCount = approvals.filter { $0.status == .pending }.count
            default: break
            }
        } catch {
            inviteApprovalsError = RedCodeUserText.message(for: error)
        }
    }

    /// 批准/拒绝待审核邀请。成功后以服务端返回的记录就地更新并重取当前筛选；失败（403/404 等）记录本地化错误并抛出。
    @discardableResult
    public func reviewInviteApproval(
        roomID: String,
        approvalID: String,
        approve: Bool,
        reason: String? = nil,
        refreshStatus: String = "pending",
        token: String
    ) async throws -> GroupInviteApprovalReviewResult {
        let extras = try requireExtras()
        let trimmedReason = reason?.trimmingCharacters(in: .whitespacesAndNewlines)
        if !approve, let trimmedReason, trimmedReason.count > GroupPresentation.rejectReasonMaxLength {
            errorMessage = RedCodeL10n.string("group_reject_reason_too_long")
            throw GroupFeatureError.rejectReasonTooLong
        }
        let result: GroupInviteApprovalReviewResult = try await runSavingOperation {
            if approve {
                return try await extras.approveInviteApproval(roomID: roomID, approvalID: approvalID, token: token)
            }
            return try await extras.rejectInviteApproval(
                roomID: roomID, approvalID: approvalID, reason: trimmedReason, token: token
            )
        }
        infoMessage = RedCodeL10n.string(approve ? "group_invite_approval_approved_done" : "group_invite_approval_rejected_done")
        await refreshInviteApprovals(roomID: roomID, status: refreshStatus, token: token)
        return result
    }

    // MARK: - 群公告

    public func loadAnnouncement(roomID: String, token: String) async {
        guard let extras else { return }
        do {
            announcement = try await extras.fetchAnnouncement(roomID: roomID, token: token)
            sectionErrors["announcement"] = nil
        } catch {
            sectionErrors["announcement"] = RedCodeUserText.message(for: error)
        }
    }

    @discardableResult
    public func saveAnnouncement(roomID: String, content: String, token: String) async throws -> GroupAnnouncement {
        let extras = try requireExtras()
        let text = String(content.prefix(GroupPresentation.announcementMaxLength))
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            errorMessage = GroupFeatureError.emptyAnnouncement.errorDescription
            throw GroupFeatureError.emptyAnnouncement
        }
        return try await runSavingOperation {
            let saved = try await extras.updateAnnouncement(roomID: roomID, content: text, token: token)
            announcement = saved
            infoMessage = RedCodeL10n.string("group_announcement_published")
            return saved
        }
    }

    public func deleteAnnouncement(roomID: String, token: String) async throws {
        let extras = try requireExtras()
        try await runSavingOperation {
            try await extras.deleteAnnouncement(roomID: roomID, token: token)
            announcement = nil
            infoMessage = RedCodeL10n.string("group_announcement_deleted")
        }
    }

    // MARK: - 群资料（名称 / 简介 / 设置）

    /// 同时提交名称与简介（Android updateSelectedRoom）；简介允许清空，名称不允许为空。
    @discardableResult
    public func updateRoomInfo(
        roomID: String,
        name: String,
        description: String,
        token: String
    ) async throws -> ChatSummary {
        let previousGroup = currentGroup
        return try await runSavingOperation {
            let room = try await api.updateRoom(roomID: roomID, name: name, description: description, token: token)
            let group = GroupSummary(
                roomID: room.id,
                name: room.name,
                ownerID: room.ownerID ?? currentGroup?.ownerID,
                currentUserRole: currentGroup?.currentUserRole,
                memberCount: members.count,
                avatarURL: room.avatarURL,
                avatarObjectKey: room.avatarObjectKey,
                updatedAt: room.updatedAt ?? Date()
            )
            currentGroup = group
            roomDescription = room.description ?? description
            groups = ([group] + groups.filter { $0.roomID != roomID }).sorted { $0.updatedAt > $1.updatedAt }
            infoMessage = RedCodeL10n.string("group_info_updated")
            return group.chatSummary
        } onError: {
            self.currentGroup = previousGroup
        }
    }

    /// 管理员设置：入群审批 / 成员可邀请 / 成员可加好友 / 人数上限。
    /// 人数上限必须大于 0 且不小于当前已加载成员数（Android updatePermissions）。
    public func updateSettings(
        roomID: String,
        joinApprovalRequired: Bool? = nil,
        memberCanInvite: Bool? = nil,
        memberCanAddFriends: Bool? = nil,
        memberCanPinMessages: Bool? = nil,
        inviteRequiresApproval: Bool? = nil,
        memberCanCreatePolls: Bool? = nil,
        memberCanContactAdmins: Bool? = nil,
        maxMembers: Int? = nil,
        token: String
    ) async throws {
        if let maxMembers, maxMembers <= 0 || maxMembers < members.count {
            errorMessage = GroupFeatureError.invalidMaxMembers.errorDescription
            throw GroupFeatureError.invalidMaxMembers
        }
        try await runSavingOperation {
            settingsSnapshot = try await api.updateGroupSettings(
                roomID: roomID,
                request: UpdateGroupSettingsRequest(
                    joinApprovalRequired: joinApprovalRequired,
                    memberCanInvite: memberCanInvite,
                    memberCanAddFriends: memberCanAddFriends,
                    memberCanPinMessages: memberCanPinMessages,
                    inviteRequiresApproval: inviteRequiresApproval,
                    memberCanCreatePolls: memberCanCreatePolls,
                    memberCanContactAdmins: memberCanContactAdmins,
                    maxMembers: maxMembers
                ),
                token: token
            )
        }
    }

    // MARK: - 转让群主 / 批量移除

    /// 转让群主：成功后刷新群资料（群主变更后当前账号变为普通成员/管理员）。
    public func transferOwner(
        roomID: String,
        newOwnerID: String,
        token: String,
        currentUserID: String
    ) async throws {
        let extras = try requireExtras()
        try await runSavingOperation {
            _ = try await extras.transferOwner(roomID: roomID, newOwnerID: newOwnerID, token: token)
            infoMessage = RedCodeL10n.string("group_owner_transferred")
        }
        try await loadGroupBundle(roomID: roomID, token: token, currentUserID: currentUserID)
        try? await refreshManagementLists(roomID: roomID, token: token)
    }

    /// 封禁成员（D15）：服务端把对方移出群并禁止再次加入，直到解封。
    /// 成功后本地先去掉该成员再重读成员列表；失败抛出，原因写入 `errorMessage`（服务端文案，如“不能封禁群主或管理员”）。
    /// 不允许封禁自己；封禁名单与解封见 `GroupBanListController`。
    public func banMember(
        roomID: String,
        userID: String,
        reason: String? = nil,
        durationDays: Int? = nil,
        token: String,
        currentUserID: String
    ) async throws {
        guard let extras else {
            errorMessage = GroupFeatureError.extrasUnavailable.errorDescription
            throw GroupFeatureError.extrasUnavailable
        }
        guard !userID.isEmpty, userID != currentUserID else { throw GroupFeatureError.noSelection }
        try await runSavingOperation {
            try await extras.banUser(roomID: roomID, userID: userID, reason: reason, durationDays: durationDays, token: token)
            dropMemberLocally(roomID: roomID, userID: userID)
            // 封禁已成功：后续刷新失败不能留下错误文案盖住成功提示（本地列表已去掉该成员）。
            try? await refreshMembers(roomID: roomID, token: token, currentUserID: currentUserID)
            try? await roomEventHandler.reconcile(roomID: roomID)
            errorMessage = nil
        }
    }

    /// 解除封禁（名单页内的解封走 `GroupBanListController.unban`，此方法保留给其它入口）。
    public func unbanMember(roomID: String, userID: String, token: String) async throws {
        guard let extras else {
            errorMessage = GroupFeatureError.extrasUnavailable.errorDescription
            throw GroupFeatureError.extrasUnavailable
        }
        try await runSavingOperation {
            try await extras.unbanUser(roomID: roomID, userID: userID, token: token)
        }
    }

    /// 批量移除成员：去重、跳过群主与自己；`ban == true` 时对普通成员调用封禁并移出（管理员仍仅移出，避免服务端拒绝）。
    /// 逐个调用，整批结束后统一刷新一次成员列表；失败的保留并汇总返回，已成功的不回滚。
    @discardableResult
    public func removeMembers(
        roomID: String,
        userIDs: [String],
        token: String,
        currentUserID: String,
        ban: Bool = false
    ) async throws -> GroupBatchRemoveResult {
        if ban && extras == nil {
            errorMessage = GroupFeatureError.extrasUnavailable.errorDescription
            throw GroupFeatureError.extrasUnavailable
        }
        var seen = Set<String>()
        let targets = userIDs.filter { id in
            guard !id.isEmpty, id != currentUserID, !seen.contains(id) else { return false }
            if members.first(where: { $0.userID == id })?.role == "owner" { return false }
            seen.insert(id)
            return true
        }
        guard !targets.isEmpty else { throw GroupFeatureError.noSelection }
        return try await runSavingOperation {
            var removed: [String] = []
            var failed: [String] = []
            var firstError: Error?
            for id in targets {
                do {
                    let role = members.first(where: { $0.userID == id })?.role
                    if ban, role == "member", let extras {
                        try await extras.banUser(roomID: roomID, userID: id, reason: nil, durationDays: nil, token: token)
                    } else {
                        try await api.removeMember(roomID: roomID, userID: id, token: token)
                    }
                    removed.append(id)
                } catch {
                    failed.append(id)
                    firstError = firstError ?? error
                }
            }
            if !removed.isEmpty {
                try? await refreshMembers(roomID: roomID, token: token, currentUserID: currentUserID)
                try? await roomEventHandler.reconcile(roomID: roomID)
            }
            if let firstError, removed.isEmpty { throw firstError }
            if let firstError { errorMessage = RedCodeUserText.message(for: firstError) }
            return GroupBatchRemoveResult(removedUserIDs: removed, failedUserIDs: failed)
        }
    }

    // MARK: - 群规则（排序 / 编辑）

    /// 上移/下移一条群规：按新顺序逐条写 order_index，无论成败最后重新拉取一次（Android moveRule）。
    public func moveRule(roomID: String, ruleID: String, direction: Int, token: String) async throws {
        let extras = try requireExtras()
        guard direction == -1 || direction == 1,
              let index = rules.firstIndex(where: { $0.id == ruleID }) else { return }
        let target = index + direction
        guard rules.indices.contains(target) else { return }
        var reordered = rules
        reordered.insert(reordered.remove(at: index), at: target)
        try await runSavingOperation {
            var writeError: Error?
            for (order, rule) in reordered.enumerated() {
                do {
                    _ = try await extras.updateRuleOrder(roomID: roomID, ruleID: rule.id, orderIndex: order, token: token)
                } catch {
                    writeError = error
                    break
                }
            }
            if let fresh = try? await api.listRules(roomID: roomID, token: token) {
                rules = fresh.sortedForRules()
            }
            if let writeError { throw writeError }
        }
    }

    // MARK: - 操作日志分页

    public func loadMoreOperationLogs(roomID: String, token: String) async {
        guard logsHasMore, !isLoadingLogs else { return }
        isLoadingLogs = true
        logsError = nil
        defer { isLoadingLogs = false }
        do {
            let page = try await api.listOperationLogs(
                roomID: roomID, limit: Self.logsPageSize, offset: operationLogs.count, token: token
            )
            let known = Set(operationLogs.map(\.id))
            operationLogs.append(contentsOf: page.filter { !known.contains($0.id) })
            logsHasMore = page.count >= Self.logsPageSize
        } catch {
            logsError = RedCodeUserText.message(for: error)
        }
    }

    // MARK: - 群头像

    /// 上传群头像：签名 -> 直传 -> 提交，成功后刷新群资料。图片压缩由调用方（视图层）完成。
    public func uploadAvatar(
        roomID: String,
        data: Data,
        fileName: String,
        contentType: String,
        token: String
    ) async throws {
        guard let mediaAPI else { throw GroupFeatureError.avatarUploadUnavailable }
        isUploadingAvatar = true
        errorMessage = nil
        defer { isUploadingAvatar = false }
        do {
            let descriptor = try await mediaAPI.requestRoomAvatarUpload(
                roomID: roomID,
                metadata: MediaUploadMetadata(fileName: fileName, contentType: contentType, fileSize: Int64(data.count)),
                token: token
            )
            if let signature = descriptor.signature {
                try await mediaAPI.upload(data: data, using: signature, defaultContentType: contentType)
            }
            let committed = try await mediaAPI.commitRoomAvatarUpload(roomID: roomID, key: descriptor.key, token: token)
            guard committed.success else {
                throw GroupFeatureError.avatarUploadRejected(committed.message)
            }
            if let room = try? await api.getRoom(roomID: roomID, token: token) {
                let group = GroupSummary(
                    roomID: room.id, name: room.name, ownerID: room.ownerID ?? currentGroup?.ownerID,
                    currentUserRole: currentGroup?.currentUserRole, memberCount: members.count,
                    avatarURL: room.avatarURL, avatarObjectKey: room.avatarObjectKey, updatedAt: room.updatedAt ?? Date()
                )
                currentGroup = group
                groups = ([group] + groups.filter { $0.roomID != roomID }).sorted { $0.updatedAt > $1.updatedAt }
            }
            infoMessage = RedCodeL10n.string("group_avatar_updated")
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }
}

extension String {
    var groupTrimmedNonEmpty: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}
