import Foundation
import Combine
import RedCodeNetworking

/// 默认（内置）贴纸包的 id 与本地化：名称/标签随界面语言，其余包使用服务端返回的名称（对应 Android `DefaultStickerText`）。
public enum DefaultStickerText {
    public static let packID = "redcode-default"

    public static func packName(_ pack: EmojiPack) -> String {
        pack.id == packID ? RedCodeL10n.string("sticker_pack_default") : pack.name
    }

    public static func itemLabel(_ item: EmojiItem) -> String? {
        let key: String?
        switch item.id {
        case "redcode-ok": key = "sticker_ok"
        case "redcode-fire": key = "sticker_fire"
        case "redcode-cheers": key = "sticker_cheers"
        default: key = nil
        }
        return key.map { RedCodeL10n.string($0) } ?? item.name
    }
}

/// 商店条目：服务端贴纸包 + 当前用户是否已添加。
public struct StickerStoreEntry: Equatable, Identifiable, Sendable {
    public let pack: EmojiPack
    public let isAdded: Bool
    public var id: String { pack.id }

    public init(pack: EmojiPack, isAdded: Bool) {
        self.pack = pack
        self.isAdded = isAdded
    }
}

public enum StickerPackError: LocalizedError, Equatable, Sendable {
    case notFound

    public var errorDescription: String? {
        RedCodeL10n.string("sticker_pack_not_found")
    }
}

/// 详情页数据：元信息 + 已添加时可见的贴纸列表。
public struct StickerPackDetail: Equatable, Sendable {
    public let pack: EmojiPack
    public let items: [EmojiItem]
    public let isAdded: Bool
}

/// 贴纸包“是否已添加 / 详情拼装”规则（对应 Android `RemoteEmojiRepository.fetchAvailablePacks` 与 `StickerPackDetailViewModel.resolvePack`）。
/// 服务端没有单独的“包详情”接口：详情 = 可用列表里的元信息 + `/emoji-packs/my` 里的贴纸项。
public enum StickerPackRules {
    /// 单包：在“我的”里即已添加；套装：自身或其任一子包在“我的”里即视为已添加。
    public static func isAdded(_ pack: EmojiPack, mine: [EmojiPack]) -> Bool {
        if mine.contains(where: { $0.id == pack.id }) { return true }
        return pack.packType == .suite && mine.contains { $0.parentID == pack.id }
    }

    public static func storeEntries(available: [EmojiPack], mine: [EmojiPack]) -> [StickerStoreEntry] {
        available.map { StickerStoreEntry(pack: $0, isAdded: isAdded($0, mine: mine)) }
    }

    public static func resolveDetail(packID: String, available: [EmojiPack], mine: [EmojiPack]) throws -> StickerPackDetail {
        guard let metadata = available.first(where: { $0.id == packID }) ?? mine.first(where: { $0.id == packID }) else {
            throw StickerPackError.notFound
        }
        let added = isAdded(metadata, mine: mine)
        let items: [EmojiItem]
        if metadata.packType == .suite {
            items = mine.filter { $0.parentID == packID }.flatMap(\.items)
        } else {
            items = mine.first(where: { $0.id == packID })?.items ?? []
        }
        return StickerPackDetail(pack: metadata, items: items.sorted { $0.sortOrder < $1.sortOrder }, isAdded: added)
    }
}

private func stickerErrorText(_ error: Error, fallbackKey: String) -> String {
    if error is CancellationError { return RedCodeL10n.string(fallbackKey) }
    if let failure = error as? NetworkFailure, failure.kind == .offline || failure.kind == .timeout {
        return RedCodeL10n.string("network_unstable")
    }
    return RedCodeUserText.message(for: error, fallbackKey: fallbackKey)
}

/// 我的表情（已添加的贴纸包）。
@MainActor
public final class MyStickersController: ObservableObject {
    @Published public private(set) var packs: [EmojiPack] = []
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var removingIDs: Set<String> = []
    @Published public private(set) var operationMessage: String?

    private let api: any EmojiAPIService
    private let tokenProvider: @MainActor () -> String?

    public init(api: any EmojiAPIService, tokenProvider: @escaping @MainActor () -> String?) {
        self.api = api
        self.tokenProvider = tokenProvider
    }

    public func refresh() async {
        guard !isLoading else { return }
        guard let token = tokenProvider() else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            packs = try await api.fetchMyPacks(token: token)
        } catch {
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_load_failed")
        }
    }

    public func remove(_ pack: EmojiPack) async {
        guard !removingIDs.contains(pack.id), let token = tokenProvider() else { return }
        removingIDs.insert(pack.id)
        errorMessage = nil
        operationMessage = nil
        defer { removingIDs.remove(pack.id) }
        do {
            try await api.removePack(packID: pack.id, token: token)
            packs.removeAll { $0.id == pack.id }
            operationMessage = RedCodeL10n.string("sticker_pack_removed")
        } catch {
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_remove_failed")
        }
    }

    public func dismissMessage() { operationMessage = nil }
}

/// 表情商店：浏览/搜索可用贴纸包，添加或移除。
@MainActor
public final class StickerStoreController: ObservableObject {
    public static let maxQueryLength = 80

    @Published public private(set) var query = ""
    @Published public private(set) var entries: [StickerStoreEntry] = []
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var mutatingIDs: Set<String> = []

    private let api: any EmojiAPIService
    private let tokenProvider: @MainActor () -> String?
    private let debounceNanoseconds: UInt64
    private var searchTask: Task<Void, Never>?

    public init(
        api: any EmojiAPIService,
        tokenProvider: @escaping @MainActor () -> String?,
        debounceNanoseconds: UInt64 = 300_000_000
    ) {
        self.api = api
        self.tokenProvider = tokenProvider
        self.debounceNanoseconds = debounceNanoseconds
    }

    public func refresh() async {
        guard !isLoading, let token = tokenProvider() else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            async let available = api.fetchAvailablePacks(token: token)
            async let mine = api.fetchMyPacks(token: token)
            entries = StickerPackRules.storeEntries(available: try await available, mine: try await mine)
        } catch {
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_store_load_failed")
        }
    }

    /// 输入变化：截断到 80 字；空串回到完整列表，非空 300ms 防抖后搜索。
    public func onQueryChange(_ value: String) {
        let normalized = String(value.prefix(Self.maxQueryLength))
        query = normalized
        errorMessage = nil
        searchTask?.cancel()
        let trimmed = normalized.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            searchTask = Task { [weak self] in await self?.refresh() }
        } else {
            let nanos = debounceNanoseconds
            searchTask = Task { [weak self] in
                try? await Task.sleep(nanoseconds: nanos)
                if Task.isCancelled { return }
                await self?.search(trimmed)
            }
        }
    }

    public func search(_ keyword: String) async {
        guard let token = tokenProvider() else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            async let found = api.searchPacks(keyword: keyword, token: token)
            async let mine = api.fetchMyPacks(token: token)
            let result = StickerPackRules.storeEntries(available: try await found, mine: try await mine)
            // 过期结果丢弃：期间输入已变化则不覆盖。
            guard query.trimmingCharacters(in: .whitespacesAndNewlines) == keyword else { return }
            entries = result
        } catch {
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_search_failed")
        }
    }

    public func toggle(_ entry: StickerStoreEntry) async {
        guard !mutatingIDs.contains(entry.id), let token = tokenProvider() else { return }
        mutatingIDs.insert(entry.id)
        errorMessage = nil
        defer { mutatingIDs.remove(entry.id) }
        do {
            if entry.isAdded {
                try await api.removePack(packID: entry.id, token: token)
            } else if entry.pack.packType == .suite {
                _ = try await api.addSuite(suiteID: entry.id, token: token)
            } else {
                try await api.addPack(packID: entry.id, token: token)
            }
            entries = entries.map { $0.id == entry.id ? StickerStoreEntry(pack: $0.pack, isAdded: !entry.isAdded) : $0 }
        } catch {
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_action_failed")
        }
    }
}

/// 贴纸包详情：未添加时只显示说明与“添加”，已添加显示贴纸列表与“移除”。
@MainActor
public final class StickerPackDetailController: ObservableObject {
    @Published public private(set) var detail: StickerPackDetail?
    @Published public private(set) var isLoading = false
    @Published public private(set) var isMutating = false
    @Published public private(set) var errorMessage: String?

    private let api: any EmojiAPIService
    private let packID: String
    private let tokenProvider: @MainActor () -> String?

    public init(api: any EmojiAPIService, packID: String, tokenProvider: @escaping @MainActor () -> String?) {
        self.api = api
        self.packID = packID
        self.tokenProvider = tokenProvider
    }

    public func refresh() async {
        guard !isLoading, let token = tokenProvider() else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            async let available = api.fetchAvailablePacks(token: token)
            async let mine = api.fetchMyPacks(token: token)
            detail = try StickerPackRules.resolveDetail(packID: packID, available: try await available, mine: try await mine)
        } catch {
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_pack_load_failed")
        }
    }

    public func toggle() async {
        guard let current = detail, !isMutating, let token = tokenProvider() else { return }
        isMutating = true
        errorMessage = nil
        do {
            if current.isAdded {
                try await api.removePack(packID: current.pack.id, token: token)
            } else if current.pack.packType == .suite {
                _ = try await api.addSuite(suiteID: current.pack.id, token: token)
            } else {
                try await api.addPack(packID: current.pack.id, token: token)
            }
            isMutating = false
            await refresh()
        } catch {
            isMutating = false
            errorMessage = stickerErrorText(error, fallbackKey: "sticker_action_failed")
        }
    }
}

public extension EmojiStickerController {
    /// 贴纸流程控制器工厂：共用同一个 API，token 取自会话。
    func makeMyStickersController(tokenProvider: @escaping @MainActor () -> String?) -> MyStickersController {
        MyStickersController(api: api, tokenProvider: tokenProvider)
    }

    func makeStoreController(tokenProvider: @escaping @MainActor () -> String?) -> StickerStoreController {
        StickerStoreController(api: api, tokenProvider: tokenProvider)
    }

    func makeDetailController(packID: String, tokenProvider: @escaping @MainActor () -> String?) -> StickerPackDetailController {
        StickerPackDetailController(api: api, packID: packID, tokenProvider: tokenProvider)
    }
}
