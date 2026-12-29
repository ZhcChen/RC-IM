import Foundation
import RedCodeNetworking

/// 群封禁名单（D15）：分页读取、加载更多与解除封禁。仅群主/管理员可用，权限由服务端兜底（普通成员 403）。
/// 解除封禁时服务端 404 表示对方已不在名单中，按“已解除”处理并重读第一页。
@MainActor
public final class GroupBanListController: ObservableObject {
    public enum Phase: Equatable {
        case idle
        case loading
        case loaded
        /// 首屏加载失败（含 403）；已有数据时的失败只写 `errorMessage`。
        case failed(String)
    }

    public static let pageSize = 50

    @Published public private(set) var phase: Phase = .idle
    @Published public private(set) var bans: [GroupBan] = []
    @Published public private(set) var total = 0
    @Published public private(set) var hasMore = false
    @Published public private(set) var isLoadingMore = false
    /// 正在解除封禁的用户。
    @Published public private(set) var busyUserID: String?
    /// 已有数据时加载更多 / 解封失败的页内提示。
    @Published public var errorMessage: String?
    /// 操作成功的轻提示。
    @Published public var toast: String?

    public let roomID: String
    private let extras: any GroupExtrasAPIService
    private var nextCursor: String?
    private var generation = 0

    public init(roomID: String, extras: any GroupExtrasAPIService) {
        self.roomID = roomID
        self.extras = extras
    }

    /// 读取第一页（进入页面 / 重试）；已有数据时失败不清空列表。
    public func load(token: String) async {
        generation += 1
        let current = generation
        if bans.isEmpty { phase = .loading }
        errorMessage = nil
        do {
            let page = try await extras.listBans(roomID: roomID, limit: Self.pageSize, cursor: nil, token: token)
            guard current == generation else { return }
            bans = Self.unique(page.bans)
            total = max(page.total, bans.count)
            nextCursor = page.nextCursor
            hasMore = page.hasMore && page.nextCursor != nil
            isLoadingMore = false
            phase = .loaded
        } catch {
            guard current == generation else { return }
            let message = RedCodeUserText.message(for: error)
            if bans.isEmpty {
                phase = .failed(message)
            } else {
                phase = .loaded
                errorMessage = message
            }
        }
    }

    /// 滚到底时读取下一页；失败保留游标，可再次触发重试。
    public func loadMore(token: String) async {
        guard phase == .loaded, hasMore, !isLoadingMore, let cursor = nextCursor else { return }
        let current = generation
        isLoadingMore = true
        errorMessage = nil
        defer { if current == generation { isLoadingMore = false } }
        do {
            let page = try await extras.listBans(roomID: roomID, limit: Self.pageSize, cursor: cursor, token: token)
            guard current == generation else { return }
            let known = Set(bans.map(\.userID))
            bans += Self.unique(page.bans).filter { !known.contains($0.userID) }
            total = max(page.total, bans.count)
            nextCursor = page.nextCursor
            hasMore = page.hasMore && page.nextCursor != nil
        } catch {
            guard current == generation else { return }
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 解除封禁：成功（204）或 404（已解除）都从列表移除；其它失败保留该行并给出可读错误。
    /// - Returns: 是否已不在封禁名单中。
    @discardableResult
    public func unban(userID: String, token: String) async -> Bool {
        guard busyUserID == nil else { return false }
        let name = bans.first { $0.userID == userID }?.displayName ?? userID
        busyUserID = userID
        errorMessage = nil
        defer { busyUserID = nil }
        do {
            try await extras.unbanUser(roomID: roomID, userID: userID, token: token)
            removeLocally(userID)
            toast = RedCodeL10n.format("v4_gm_bans_unban_done", name)
            return true
        } catch let failure as NetworkFailure where failure.statusCode == 404 {
            removeLocally(userID)
            toast = RedCodeL10n.string("v4_gm_bans_already_lifted")
            await load(token: token)
            return true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    private func removeLocally(_ userID: String) {
        guard let index = bans.firstIndex(where: { $0.userID == userID }) else { return }
        bans.remove(at: index)
        total = max(0, total - 1)
    }

    private static func unique(_ list: [GroupBan]) -> [GroupBan] {
        var seen = Set<String>()
        return list.filter { seen.insert($0.userID).inserted }
    }
}

extension GroupManagementController {
    /// 封禁名单控制器；没有注入扩展接口时为 nil。
    public func makeBanListController(roomID: String) -> GroupBanListController? {
        guard let extras else { return nil }
        return GroupBanListController(roomID: roomID, extras: extras)
    }
}
