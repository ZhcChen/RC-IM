import Foundation

/// 打开中的群会话收到群事件后的权限重读调度（011 T045；独立审查 M1 / L3 修复）。
///
/// - 0.4 秒内的多条事件合并成一次重读（每来一条都重新计时）。
/// - “涉及群主变化”标记按“任一次为真即为真”合并：先到 `group_owner_transferred`、后到 `room_updated` 时，
///   最后执行的那次仍会重读“清空聊天记录”权限。标记只在一次重读**完整执行且未被取消**后才清零，
///   重读进行中被新事件打断时，标记留给下一次。
/// - 每次排期递增代次号；`perform` 可用 `isCurrent()` 在网络请求返回后判断自己是否已被后来的排期取代，
///   被取代或已取消时不写回结果（避免旧结果覆盖新结果）。
@MainActor
final class GroupEventRefreshCoalescer {
    typealias Perform = @MainActor (_ ownership: Bool, _ isCurrent: @escaping @MainActor () -> Bool) async -> Void

    private let delayNanoseconds: UInt64
    private var task: Task<Void, Never>?
    private(set) var pendingOwnership = false
    private(set) var generation = 0

    init(delayNanoseconds: UInt64 = 400_000_000) {
        self.delayNanoseconds = delayNanoseconds
    }

    /// 排期一次重读；`ownership` 与尚未完成的排期合并。
    func schedule(ownership: Bool, perform: @escaping Perform) {
        pendingOwnership = pendingOwnership || ownership
        generation &+= 1
        let scheduled = generation
        task?.cancel()
        task = Task { @MainActor [weak self, delayNanoseconds] in
            try? await Task.sleep(nanoseconds: delayNanoseconds)
            guard let self, !Task.isCancelled, self.generation == scheduled else { return }
            let ownership = self.pendingOwnership
            await perform(ownership) { [weak self] in
                guard let self else { return false }
                return !Task.isCancelled && self.generation == scheduled
            }
            // 只有完整执行（未被新排期打断）才消费标记。
            if !Task.isCancelled, self.generation == scheduled {
                self.pendingOwnership = false
                self.task = nil
            }
        }
    }

    /// 页面离开时取消；未执行的标记一并丢弃（重新进入会话会全量重读）。
    func cancel() {
        task?.cancel()
        task = nil
        pendingOwnership = false
        generation &+= 1
    }

    /// 测试用：等待当前排期结束。
    func waitForIdle() async {
        await task?.value
    }
}
