import Foundation

/// 附件原文件下载的进程内协调器：按 object key 去重在途下载，并限制同时下载数。
///
/// 气泡自动下载、点击下载与全屏预览都经 `AttachmentContentView.fetchFile` 走这里：同一附件同一时刻只下一份，
/// 后来者复用在途任务；所有等待者都取消后才取消下载（排队中的直接放弃）。下载整块进内存，并发上限避免
/// 一屏气泡同时拉多份大文件。
@MainActor
public final class AttachmentDownloadCoordinator {
    public static let shared = AttachmentDownloadCoordinator(maxConcurrent: 3)

    private struct Entry {
        let id: UUID
        let task: Task<URL?, Error>
        var waiters: Set<UUID>
    }

    private let maxConcurrent: Int
    private var entries: [String: Entry] = [:]
    private var running = 0
    private var permitWaiters: [CheckedContinuation<Void, Never>] = []
    /// 测试观测：曾同时运行的最大下载数、实际执行的下载次数。
    private var peakRunning = 0
    private var startedCount = 0

    public init(maxConcurrent: Int) {
        self.maxConcurrent = max(1, maxConcurrent)
    }

    /// 取 `key` 对应的文件：有在途下载就等它，否则排队执行 `operation`。
    public func fetch(key: String, operation: @escaping () async throws -> URL?) async throws -> URL? {
        let waiter = UUID()
        let entry: Entry
        if var existing = entries[key] {
            existing.waiters.insert(waiter)
            entries[key] = existing
            entry = existing
        } else {
            let id = UUID()
            let task = Task<URL?, Error> { @MainActor [weak self] in
                guard let self else { throw CancellationError() }
                return try await self.runWithPermit(operation)
            }
            entry = Entry(id: id, task: task, waiters: [waiter])
            entries[key] = entry
        }
        defer { remove(waiter: waiter, key: key, id: entry.id, cancelIfLast: false) }
        return try await withTaskCancellationHandler {
            try await entry.task.value
        } onCancel: {
            Task { @MainActor [weak self] in
                self?.remove(waiter: waiter, key: key, id: entry.id, cancelIfLast: true)
            }
        }
    }

    func statsForTests() -> (peakRunning: Int, started: Int, inFlight: Int) {
        (peakRunning, startedCount, entries.count)
    }

    private func runWithPermit(_ operation: () async throws -> URL?) async throws -> URL? {
        while running >= maxConcurrent {
            await withCheckedContinuation { permitWaiters.append($0) }
        }
        // 排队期间所有等待者都已离开：不再下载，并把名额让给下一个排队者（否则它会一直等）。
        if Task.isCancelled {
            if running < maxConcurrent, !permitWaiters.isEmpty { permitWaiters.removeFirst().resume() }
            throw CancellationError()
        }
        running += 1
        peakRunning = max(peakRunning, running)
        startedCount += 1
        defer {
            running -= 1
            if !permitWaiters.isEmpty { permitWaiters.removeFirst().resume() }
        }
        return try await operation()
    }

    /// 等待者离开（拿到结果、失败或被取消）。最后一个离开时移除条目；若是因取消离开则同时取消共享下载
    /// （成功的结果已在缓存里，下次走缓存）。同一等待者重复移除无副作用。
    private func remove(waiter: UUID, key: String, id: UUID, cancelIfLast: Bool) {
        guard var entry = entries[key], entry.id == id, entry.waiters.remove(waiter) != nil else { return }
        if entry.waiters.isEmpty {
            if cancelIfLast { entry.task.cancel() }
            entries[key] = nil
        } else {
            entries[key] = entry
        }
    }
}
