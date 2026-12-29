import Foundation
import Combine
import RedCodeNetworking

public enum GroupJoinError: Equatable, Sendable {
    case invalidID
    case connection
    case timeout
    case unavailable
    case failed

    public var messageKey: String {
        switch self {
        case .invalidID: return "group_join_invalid_id"
        case .connection: return "network_unstable"
        case .timeout: return "network_request_timeout"
        case .unavailable: return "group_service_unavailable"
        case .failed: return "group_join_failed"
        }
    }

    /// 网络错误分类（Android toJoinError）：离线 / 超时 / 5xx / 其它。
    static func classify(_ error: Error) -> GroupJoinError {
        guard let failure = error as? NetworkFailure else { return .failed }
        switch failure.kind {
        case .offline: return .connection
        case .timeout: return .timeout
        case .server: return .unavailable
        default: return .failed
        }
    }
}

/// 加群页状态机（Android GroupJoinState + GroupManagementViewModel 的加群部分）：
/// 输入/扫码得到群 ID -> 查询加入状态 -> 申请入群 / 直接加入 / 打开群聊。
/// 用 generation 丢弃过期响应，防止输入框改动后旧请求覆盖新状态。
@MainActor
public final class GroupJoinController: ObservableObject {
    @Published public private(set) var groupID: String
    @Published public private(set) var message = ""
    @Published public private(set) var status: GroupJoinStatus?
    @Published public private(set) var isLoading = false
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var error: GroupJoinError?
    /// 加入成功（或本就是成员）后的群 ID，页面据此刷新群列表。
    @Published public private(set) var joinedRoomID: String?

    private let rooms: any RoomAPIService
    private let extras: any GroupExtrasAPIService
    private var generation = 0

    public init(
        rooms: any RoomAPIService,
        extras: any GroupExtrasAPIService,
        initialGroupID: String = ""
    ) {
        self.rooms = rooms
        self.extras = extras
        self.groupID = initialGroupID.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    public var isBusy: Bool { isLoading || isSubmitting }

    public var presentation: GroupJoinPresentation? {
        status.map(GroupJoinPresentation.init(status:))
    }

    /// 编辑群 ID 会作废进行中的请求并清空结果。
    public func setGroupID(_ value: String) {
        generation += 1
        groupID = value.trimmingCharacters(in: .whitespacesAndNewlines)
        status = nil
        error = nil
        isLoading = false
        isSubmitting = false
    }

    public func setMessage(_ value: String) {
        guard !isBusy else { return }
        message = String(value.prefix(GroupPresentation.joinMessageMaxLength))
        error = nil
    }

    public func refreshStatus(token: String) async {
        guard !isBusy else { return }
        let id = groupID
        guard GroupJoinLink.isValidGroupID(id) else {
            status = nil
            error = .invalidID
            return
        }
        generation += 1
        let current = generation
        isLoading = true
        error = nil
        defer { if current == generation { isLoading = false } }
        do {
            let fetched = try await extras.fetchJoinStatus(roomID: id, token: token)
            guard current == generation else { return }
            // 防御：返回的必须是同一个群，且必须是群聊。
            guard fetched.room.id.caseInsensitiveCompare(id) == .orderedSame, fetched.room.roomType == "group" else {
                status = nil
                error = .failed
                return
            }
            status = fetched
        } catch {
            guard current == generation else { return }
            status = nil
            self.error = GroupJoinError.classify(error)
        }
    }

    /// 需要审批的群：提交申请（已有待处理/已通过的申请不可重复提交）。
    public func submitRequest(token: String) async {
        guard let status, !isBusy, !status.isMember, status.joinApprovalRequired else { return }
        if status.request?.status == .pending || status.request?.status == .approved { return }
        let current = generation
        isSubmitting = true
        error = nil
        defer { if current == generation { isSubmitting = false } }
        do {
            let request = try await rooms.createJoinRequest(
                roomID: status.room.id,
                message: message.trimmingCharacters(in: .whitespacesAndNewlines).groupTrimmedNonEmpty,
                token: token
            )
            guard current == generation else { return }
            guard request.roomID == status.room.id else {
                error = .failed
                return
            }
            self.status = status.replacing(request: request)
        } catch {
            guard current == generation else { return }
            self.error = GroupJoinError.classify(error)
        }
    }

    /// 无需审批，或审批已通过：直接加入。
    public func join(token: String) async {
        guard let status, !isBusy, !status.isMember else { return }
        if status.joinApprovalRequired && status.request?.status != .approved { return }
        let current = generation
        isSubmitting = true
        error = nil
        defer { if current == generation { isSubmitting = false } }
        do {
            try await extras.joinGroup(roomID: status.room.id, token: token)
            guard current == generation else { return }
            self.status = status.replacing(isMember: true)
            joinedRoomID = status.room.id
        } catch {
            guard current == generation else { return }
            self.error = GroupJoinError.classify(error)
        }
    }

    /// 页面主按钮：按 `GroupJoinPresentation.action` 分发。打开群聊由页面处理。
    public func performPrimaryAction(token: String) async {
        switch presentation?.action {
        case .apply, .reapply:
            await submitRequest(token: token)
        case .join:
            await join(token: token)
        case .openChat, .none:
            break
        }
    }
}
