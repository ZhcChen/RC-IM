import Foundation
import Combine
import RedCodeNetworking

/// 会话级投票状态。所有迟到结果以会话 generation 和请求版本隔离。
@MainActor
public final class PollController: ObservableObject {
    @Published public private(set) var polls: [String: ChatPoll] = [:]
    @Published public private(set) var selected: [String: Set<String>] = [:]
    @Published public private(set) var errors: [String: String] = [:]
    @Published public private(set) var busy: Set<String> = []
    @Published public private(set) var available = false
    @Published public private(set) var creating = false
    @Published public private(set) var createUncertain = false
    @Published public private(set) var createError: String?
    public private(set) var userID = ""
    private let api: any PollAPIService
    private var roomID = ""
    private var token = ""
    private var generation = 0
    private var requests: [String: Int] = [:]
    private var dirty: Set<String> = []

    public init(api: any PollAPIService) { self.api = api }

    /// 打开会话时调用。卡片的 `.task(id:)` 只触发一次：打开会话时先用本地缓存渲染出卡片，
    /// 它们的 `load` 可能早于本方法（roomID 还为空）或落在运行时检查的 await 期间（`available` 还是 false），
    /// 这些请求都不会真正发出。这里保留这些待加载 ID，运行时可用后统一补拉，避免卡片一直转圈。
    public func configure(roomID: String, token: String, userID: String) async {
        let pending = Set(requests.keys)
        reset()
        self.roomID = roomID; self.token = token; self.userID = userID
        for id in pending { requests[id] = 0 }
        let generation = generation
        await refreshRuntime()
        guard generation == self.generation, available else { return }
        let missing = requests.keys.filter { polls[$0] == nil }.sorted()
        guard !missing.isEmpty else { return }
        // 并发补拉且不阻塞 configure（调用方随后还要拉历史消息）。
        pendingLoads = missing.map { id in Task { [weak self] in await self?.load(id) } }
    }

    /// configure 之后补拉中的卡片（测试用来等待补拉完成）。
    private var pendingLoads: [Task<Void, Never>] = []

    func waitForPendingLoads() async {
        for task in pendingLoads { await task.value }
    }

    private func refreshRuntime() async {
        let generation = generation
        do {
            let runtime = try await api.runtime()
            guard generation == self.generation else { return }
            available = runtime.serverStorageMode == "persist" && runtime.contentAuditMode == "plaintext"
        } catch { if generation == self.generation { available = false } }
    }
    public func reset() {
        generation += 1
        pendingLoads.forEach { $0.cancel() }; pendingLoads = []
        roomID = ""; token = ""; userID = ""
        polls = [:]; selected = [:]; errors = [:]; busy = []; requests = [:]; dirty = []
        available = false; creating = false; createUncertain = false; createError = nil
    }
    public func load(_ id: String, restoreSelection: Bool = false) async {
        // 先登记再判断：会话还没 configure / 运行时还没确认时，由 configure 补拉。
        if requests[id] == nil { requests[id] = 0 }
        guard !roomID.isEmpty else { return }
        guard available else { return }
        let generation = generation
        let request = (requests[id] ?? 0) + 1
        requests[id] = request
        do {
            let value = try await api.get(id: id, token: token)
            guard generation == self.generation, requests[id] == request, value.poll.roomID == roomID else { return }
            polls[id] = value; errors[id] = nil
            if restoreSelection || !dirty.contains(id) {
                selected[id] = Set(value.myOptionIDs)
                dirty.remove(id)
            }
        } catch {
            guard generation == self.generation, requests[id] == request else { return }
            errors[id] = RedCodeUserText.message(for: error)
        }
    }
    public func toggle(_ optionID: String, pollID: String) {
        guard available, !busy.contains(pollID), let poll = polls[pollID], poll.poll.closedAt == nil else { return }
        var choices = selected[pollID] ?? []
        if poll.poll.multiple {
            if !choices.insert(optionID).inserted { choices.remove(optionID) }
        } else { choices = [optionID] }
        selected[pollID] = choices
        dirty.insert(pollID)
    }
    public enum Action { case vote, clear, close }
    public func perform(_ action: Action, id: String) async {
        guard available, !busy.contains(id), let poll = polls[id], poll.poll.closedAt == nil else { return }
        if case .close = action, poll.poll.creatorID != userID { return }
        let choices = Array(selected[id] ?? []).sorted()
        if case .vote = action, choices.isEmpty { return }
        let generation = generation
        busy.insert(id); errors[id] = nil
        defer { if generation == self.generation { busy.remove(id) } }
        do {
            switch action {
            case .vote: try await api.vote(id: id, optionIDs: choices, token: token)
            case .clear: try await api.clear(id: id, token: token)
            case .close: try await api.close(id: id, token: token)
            }
            guard generation == self.generation else { return }
            dirty.remove(id)
            await load(id, restoreSelection: true)
        } catch {
            if generation == self.generation { errors[id] = RedCodeUserText.message(for: error) }
        }
    }
    /// 打开全新的创建表单；旧表单的不确定请求仍不可直接重试。
    public func beginCreation() {
        guard !creating else { return }
        createUncertain = false
        createError = nil
    }
    /// true 表示应补拉历史，包括服务器可能已经成功的超时/解析失败。
    public func create(question: String, options: [String], multiple: Bool) async -> Bool {
        guard available, !creating, !createUncertain else { return false }
        let request: CreatePollRequest
        do { request = try CreatePollRequest(roomID: roomID, question: question, multiple: multiple, options: options) }
        catch { createError = RedCodeL10n.string("poll_invalid"); return false }
        let generation = generation
        creating = true; createError = nil
        defer { if generation == self.generation { creating = false } }
        do {
            _ = try await api.create(request, token: token)
            guard generation == self.generation else { return false }
            return true
        } catch {
            guard generation == self.generation else { return false }
            let uncertain = Self.isCreationUncertain(error)
            createUncertain = uncertain
            createError = uncertain ? RedCodeL10n.string("poll_uncertain") : (Self.definitiveMessage(for: error))
            return uncertain
        }
    }
    /// 创建失败是否属于“结果不确定”（请求可能已落库）：4xx 明确拒绝之外的超时/5xx/解析失败/无状态码。
    nonisolated static func isCreationUncertain(_ error: Error) -> Bool {
        let failure = error as? NetworkFailure
        let definitiveRejection = failure?.statusCode.map { (400...499).contains($0) } ?? false
        return !definitiveRejection && (failure == nil || [.offline, .timeout, .server, .decoding, .invalidResponse, .unknown, .cancelled].contains(failure!.kind))
    }

    /// 明确被服务端拒绝时的文案：优先服务端消息，缺失则用通用失败文案。
    nonisolated static func definitiveMessage(for error: Error) -> String {
        RedCodeUserText.message(for: error, fallbackKey: "poll_failed")
    }

    /// 投票入口不可用时的“重新检查”（对应 Android `retry-poll-availability`）。
    public func retryAvailability() async {
        await refreshRuntime()
    }

    public func refreshVisible() async {
        await refreshRuntime()
        for id in Array(requests.keys) { await load(id) }
    }
}
