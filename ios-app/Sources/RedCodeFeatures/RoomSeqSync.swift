import Foundation
import RedCodeNetworking
import RedCodeStorage

/// 017 房间序号同步的取值（三端一致，取自 specs/017-room-seq/plan.md D4 与桌面 `desktop/core/src/timeline.c`）。
public enum RoomSeqSyncPolicy {
    /// 实时帧跳号后等多久再发起补拉（覆盖跨节点乱序，plan D4 建议 800 ms）。
    public static let gapWait: TimeInterval = 0.8
    /// 补拉失败的退避（秒）：1 / 2 / 5 / 10，之后沿用最后一档（与桌面 `k_backoff_ms` 一致）。
    public static let backoff: [TimeInterval] = [1, 2, 5, 10]
    /// 积压阈值（spec Q5）：`latest_seq - synced_seq` 超过它不逐页追平，改为加载最新一页并记录缺口边界。
    public static let backlogThreshold: Int64 = 500
    /// `sync` 的页大小（服务端默认 100、上限 200）。
    public static let syncPageSize = 100
    /// 一次追平最多拉的页数；超过视为积压，同样改为最新一页（与桌面 `TL_PAGES` 一致）。
    public static let maxPages = 10
    /// 连续失败多少次后停止自动重试（等下一次实时帧 / 重连 / 回前台再触发）。
    public static let maxAutomaticRetries = 4
    /// 瞬时失败（会话/协议状态类）至少持续这么久，才允许把消息降级为未解密占位：网络或会话抖动几十秒不能造成永久降级。
    public static let degradeAfter: TimeInterval = 60
    /// 退避次数用尽后，E2EE 类瞬时失败仍会按这个固定间隔自动重试，直到满足降级条件；否则失败的恰好是最后一条消息时
    /// 不会再有任何外部触发，房间会一直卡住。网络类错误不走这条，仍按退避上限放弃。
    public static let e2eeRetryInterval: TimeInterval = 10
}

/// 一条带序号的实时帧相对本地连续已同步序号的位置。
public enum RoomSeqLiveOutcome: Equatable, Sendable {
    /// 没有序号（旧服务端 / relay_only）或房间尚未建立同步状态：不做检测，沿用旧逻辑。
    case unsequenced
    /// `seq <= synced_seq`：已知消息，只按 id 去重合并。
    case duplicate
    /// `seq == synced_seq + 1`（或与已收到的更高序号接上）：连续，已推进。
    case advanced
    /// `seq > synced_seq + 1`：出现空洞，显示这条但等乱序窗口后补拉。
    case gap
}

/// 每房间的序号同步状态（`synced_seq`、已知 `latest_seq`、缺口边界）与补拉退避。
///
/// 状态持久化在本地库（`redCodeRoomSyncRecord`），首次访问时懒加载。只做状态与判断，不发请求：
/// 补拉由 `ChatDetailController.syncBySeq` 执行（需要 API、解密与合并）。
@MainActor
public final class RoomSeqBook {
    private let store: any MessageCacheStore
    private var states: [String: RoomSyncState] = [:]
    private var loaded: Set<String> = []
    /// 已收到、但前面还有空洞的实时帧序号（内存）：空洞补齐时一并吸收。
    private var ahead: [String: Set<Int64>] = [:]
    private var failures: [String: Int] = [:]
    private var droppedAttempts: [String: (anchor: Int64, count: Int, since: Date)] = [:]

    public init(store: any MessageCacheStore) {
        self.store = store
        // 缓存被清空（清空聊天记录、删除聊天、退出登录 / 换账号）：库里的同步记录已删，进程内状态同步作废，
        // 不能让下一个账号沿用旧账号的 synced_seq 与缺口边界。
        store.observeClears { [weak self] roomID in
            if let roomID { self?.reset(roomID: roomID) } else { self?.resetAll() }
        }
    }

    /// 同一个本地消息缓存共用一份状态：会话页控制器与实时控制器各自拿到的是同一个对象，
    /// 不会因为谁先创建而各持一份内存副本、互相覆盖。
    private static var registry: [ObjectIdentifier: RoomSeqBook] = [:]

    public static func shared(for store: any MessageCacheStore) -> RoomSeqBook {
        let key = ObjectIdentifier(store)
        if let existing = registry[key] { return existing }
        let book = RoomSeqBook(store: store)
        registry[key] = book
        return book
    }

    public func state(roomID: String) -> RoomSyncState? {
        if !loaded.contains(roomID) {
            loaded.insert(roomID)
            if let saved = try? store.loadRoomSyncState(roomID: roomID) { states[roomID] = saved }
        }
        return states[roomID]
    }

    public func syncedSeq(roomID: String) -> Int64? { state(roomID: roomID)?.syncedSeq }

    /// 首次建立状态（本地没有该房间序号信息）：以一页消息里最大的序号为连续已同步序号。
    public func seed(roomID: String, syncedSeq: Int64, latestSeq: Int64? = nil) {
        var next = RoomSyncState(roomID: roomID, syncedSeq: syncedSeq, latestSeq: max(latestSeq ?? syncedSeq, syncedSeq))
        if let old = state(roomID: roomID) {
            next.gapFromSeq = old.gapFromSeq
            next.gapToSeq = old.gapToSeq
        }
        ahead[roomID] = nil
        commit(next)
    }

    /// 实时帧 / 发送回执的序号落点。已跟踪的房间才检测；同时抬高已知 `latest_seq`。
    @discardableResult
    public func observeLive(roomID: String, seq: Int64?) -> RoomSeqLiveOutcome {
        guard let seq, seq > 0, var current = state(roomID: roomID) else { return .unsequenced }
        current.latestSeq = max(current.latestSeq ?? 0, seq)
        if seq <= current.syncedSeq {
            commit(current)
            return .duplicate
        }
        if seq == current.syncedSeq + 1 {
            current.syncedSeq = absorbAhead(roomID: roomID, from: seq)
            commit(current)
            return .advanced
        }
        ahead[roomID, default: []].insert(seq)
        commit(current)
        return .gap
    }

    /// 还有已收到但前面有空洞的实时帧。
    public func hasPendingGap(roomID: String) -> Bool {
        guard let current = state(roomID: roomID), var set = ahead[roomID] else { return false }
        set = set.filter { $0 > current.syncedSeq }
        ahead[roomID] = set.isEmpty ? nil : set
        return !set.isEmpty
    }

    /// 会话列表 / `sync` 响应给出的房间最大序号。
    public func noteLatest(roomID: String, latestSeq: Int64) {
        guard var current = state(roomID: roomID), latestSeq > (current.latestSeq ?? 0) else { return }
        current.latestSeq = latestSeq
        commit(current)
    }

    /// 本地落后于服务端：已知的 `latest_seq` 大于连续已同步序号（未建立状态的房间打开时才追平，不算落后）。
    public func isBehind(roomID: String) -> Bool {
        guard let current = state(roomID: roomID), let latest = current.latestSeq else { return false }
        return latest > current.syncedSeq
    }

    /// `sync` 一页成功：把连续已同步序号推进到 `through_seq`（含其间的合法空号），并吸收已收到的更高序号。
    public func advance(roomID: String, throughSeq: Int64, latestSeq: Int64?) {
        guard var current = state(roomID: roomID) else { return }
        if throughSeq > current.syncedSeq {
            current.syncedSeq = absorbAhead(roomID: roomID, from: throughSeq)
        }
        current.latestSeq = max(current.latestSeq ?? 0, latestSeq ?? 0, current.syncedSeq)
        commit(current)
    }

    /// 积压过多：记录缺口边界 `(from, to)`（开区间）；`synced_seq` 同时跳到最新一页。
    public func recordBacklog(roomID: String, newSyncedSeq: Int64, gapFrom: Int64, gapTo: Int64, latestSeq: Int64?) {
        var next = RoomSyncState(
            roomID: roomID,
            syncedSeq: newSyncedSeq,
            latestSeq: max(latestSeq ?? newSyncedSeq, newSyncedSeq)
        )
        if gapTo - gapFrom > 1 {
            // 已有未补回的缺口时保留更早的起点（向下合并为一段）。
            next.gapFromSeq = min(state(roomID: roomID)?.gapFromSeq ?? gapFrom, gapFrom)
            next.gapToSeq = gapTo
        } else if let old = state(roomID: roomID), old.hasGap {
            next.gapFromSeq = old.gapFromSeq
            next.gapToSeq = old.gapToSeq
        }
        ahead[roomID] = nil
        commit(next)
    }

    /// 缺口的下沿被补回到 `seq`（上滑历史时按序号补回）；补齐后清除。
    public func shrinkGap(roomID: String, fromSeq seq: Int64) {
        guard var current = state(roomID: roomID), let from = current.gapFromSeq, let to = current.gapToSeq else { return }
        if seq + 1 >= to {
            current.gapFromSeq = nil
            current.gapToSeq = nil
        } else if seq > from {
            current.gapFromSeq = seq
        }
        commit(current)
    }

    public func clearGap(roomID: String) {
        guard var current = state(roomID: roomID), current.hasGap else { return }
        current.gapFromSeq = nil
        current.gapToSeq = nil
        commit(current)
    }

    /// 清除全部房间状态（退出登录 / 清空全部缓存）。
    public func resetAll() {
        states.removeAll()
        ahead.removeAll()
        failures.removeAll()
        droppedAttempts.removeAll()
        loaded.removeAll()
    }

    /// 清除房间状态（本地缓存被清空）。
    public func reset(roomID: String) {
        states[roomID] = nil
        ahead[roomID] = nil
        failures[roomID] = nil
        droppedAttempts[roomID] = nil
        loaded.insert(roomID)
    }

    // MARK: 退避

    /// 记录一次补拉失败，返回下次重试前应等待的秒数；连续失败超过上限返回 nil（不再自动重试）。
    public func recordFailure(roomID: String) -> TimeInterval? {
        let count = (failures[roomID] ?? 0) + 1
        failures[roomID] = count
        guard count <= RoomSeqSyncPolicy.maxAutomaticRetries else { return nil }
        let table = RoomSeqSyncPolicy.backoff
        return table[min(count - 1, table.count - 1)]
    }

    public func recordSuccess(roomID: String) {
        failures[roomID] = nil
        droppedAttempts[roomID] = nil
    }

    /// 同一缺口位置（`anchor`，即安全推进到的序号）上连续遇到无法解码 / 无法解析消息的次数；换了位置从 1 重新计。
    public func recordDroppedAttempt(roomID: String, anchor: Int64, now: Date = Date()) -> Int {
        let previous = droppedAttempts[roomID]
        let same = previous?.anchor == anchor
        let count = (same ? previous!.count : 0) + 1
        droppedAttempts[roomID] = (anchor, count, same ? previous!.since : now)
        return count
    }

    /// 当前位置首次失败至今经过的秒数（没有记录为 0）。
    public func droppedAttemptAge(roomID: String, now: Date = Date()) -> TimeInterval {
        guard let since = droppedAttempts[roomID]?.since else { return 0 }
        return now.timeIntervalSince(since)
    }

    public func failureCount(roomID: String) -> Int { failures[roomID] ?? 0 }

    // MARK: 内部

    private func absorbAhead(roomID: String, from seq: Int64) -> Int64 {
        var synced = seq
        if var set = ahead[roomID] {
            while set.contains(synced + 1) { synced += 1 }
            set = set.filter { $0 > synced }
            ahead[roomID] = set.isEmpty ? nil : set
        }
        return synced
    }

    private func commit(_ next: RoomSyncState) {
        guard states[next.roomID] != next else { return }
        states[next.roomID] = next
        try? store.saveRoomSyncState(next)
    }
}
