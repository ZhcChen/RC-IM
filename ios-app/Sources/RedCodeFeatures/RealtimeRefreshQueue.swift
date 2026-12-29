import Foundation

/// 实时事件触发的“全量重读”放到事件循环之外执行（iOS 独立审查 M5）。
///
/// - 每个 key 同一时间只有一个重读在跑；重读期间同 key 又来事件时只记一次“待重读”（标记按 OR 合并），
///   当前这次结束后再跑一次，保证最后一条事件之后的服务端状态一定会被读到（顺序语义），又不会排出一串重复请求（去重）。
/// - 调用方 `submit` 立即返回，事件循环继续处理后续消息。
@MainActor
final class RealtimeRefreshQueue<Key: Hashable> {
    typealias Work = @MainActor (_ key: Key, _ flag: Bool) async -> Void

    private var running: [Key: (id: Int, task: Task<Void, Never>)] = [:]
    private var pending: [Key: Bool] = [:]
    private var nextID = 0

    func submit(_ key: Key, flag: Bool = false, work: @escaping Work) {
        if running[key] != nil {
            pending[key] = (pending[key] ?? false) || flag
            return
        }
        nextID &+= 1
        let id = nextID
        let task = Task { @MainActor [weak self] in
            var current = flag
            while true {
                await work(key, current)
                guard let self else { return }
                // `cancelAll` 之后同 key 可能已启动新一轮：只清理属于自己的登记。
                guard self.running[key]?.id == id else { return }
                guard !Task.isCancelled, let next = self.pending.removeValue(forKey: key) else {
                    self.running[key] = nil
                    return
                }
                current = next
            }
        }
        running[key] = (id, task)
    }

    func cancelAll() {
        running.values.forEach { $0.task.cancel() }
        running.removeAll()
        pending.removeAll()
    }

    var isIdle: Bool { running.isEmpty }

    /// 测试用：等到所有 key 都跑完（含合并出的补跑）。
    func waitUntilIdle() async {
        while let entry = running.values.first {
            await entry.task.value
        }
    }
}
