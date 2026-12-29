import XCTest
import RedCodeNetworking
@testable import RedCodeFeatures

private actor StickerFakeAPI: EmojiAPIService {
    var available: [EmojiPack]
    var mine: [EmojiPack]
    var searchResult: [EmojiPack] = []
    var failure: Error?
    private(set) var added: [String] = []
    private(set) var suitesAdded: [String] = []
    private(set) var removed: [String] = []
    private(set) var searches: [String] = []

    init(available: [EmojiPack] = [], mine: [EmojiPack] = []) {
        self.available = available
        self.mine = mine
    }

    func setFailure(_ error: Error?) { failure = error }
    func setSearchResult(_ packs: [EmojiPack]) { searchResult = packs }

    func fetchMyPacks(token: String) async throws -> [EmojiPack] {
        if let failure { throw failure }
        return mine
    }

    func fetchAvailablePacks(token: String) async throws -> [EmojiPack] {
        if let failure { throw failure }
        return available
    }

    func searchPacks(keyword: String, token: String) async throws -> [EmojiPack] {
        if let failure { throw failure }
        searches.append(keyword)
        return searchResult
    }

    func addPack(packID: String, token: String) async throws {
        if let failure { throw failure }
        added.append(packID)
        if let pack = available.first(where: { $0.id == packID }) { mine.append(pack) }
    }

    func removePack(packID: String, token: String) async throws {
        if let failure { throw failure }
        removed.append(packID)
        mine.removeAll { $0.id == packID }
    }

    func addSuite(suiteID: String, token: String) async throws -> Int {
        if let failure { throw failure }
        suitesAdded.append(suiteID)
        return 2
    }

    func fetchSuitePacks(suiteID: String, token: String) async throws -> [EmojiPack] { [] }
    func emojiDownloadURL(objectKey: String, token: String, expiresInSeconds: Int) async throws -> URL? { nil }
}

private func item(_ id: String, pack: String, order: Int = 0) -> EmojiItem {
    EmojiItem(id: id, packID: pack, imageURL: "", imageObjectKey: "emoji-items/\(id).png", name: id, sortOrder: order)
}

private func pack(_ id: String, type: EmojiPackType = .single, parent: String? = nil, items: [EmojiItem] = []) -> EmojiPack {
    EmojiPack(id: id, name: id.uppercased(), packType: type, parentID: parent, items: items)
}

final class StickerPackRulesTests: XCTestCase {
    func testSingleAddedWhenInMine() {
        XCTAssertTrue(StickerPackRules.isAdded(pack("a"), mine: [pack("a")]))
        XCTAssertFalse(StickerPackRules.isAdded(pack("a"), mine: [pack("b")]))
    }

    func testSuiteAddedWhenAnyChildIsInMine() {
        let suite = pack("s", type: .suite)
        XCTAssertTrue(StickerPackRules.isAdded(suite, mine: [pack("c1", parent: "s")]))
        XCTAssertFalse(StickerPackRules.isAdded(suite, mine: [pack("c1", parent: "other")]))
    }

    func testDetailForUnaddedPackHasNoItemsAndAddedSuiteCollectsChildItemsInOrder() throws {
        let unadded = try StickerPackRules.resolveDetail(packID: "a", available: [pack("a")], mine: [])
        XCTAssertFalse(unadded.isAdded)
        XCTAssertTrue(unadded.items.isEmpty)

        let suite = pack("s", type: .suite)
        let mine = [
            pack("c2", parent: "s", items: [item("i3", pack: "c2", order: 3)]),
            pack("c1", parent: "s", items: [item("i1", pack: "c1", order: 1), item("i2", pack: "c1", order: 2)]),
        ]
        let detail = try StickerPackRules.resolveDetail(packID: "s", available: [suite], mine: mine)
        XCTAssertTrue(detail.isAdded)
        XCTAssertEqual(detail.items.map(\.id), ["i1", "i2", "i3"])
    }

    func testDetailFallsBackToMineMetadataAndThrowsWhenMissing() throws {
        let detail = try StickerPackRules.resolveDetail(packID: "m", available: [], mine: [pack("m", items: [item("x", pack: "m")])])
        XCTAssertTrue(detail.isAdded)
        XCTAssertEqual(detail.items.count, 1)
        XCTAssertThrowsError(try StickerPackRules.resolveDetail(packID: "none", available: [], mine: [])) {
            XCTAssertEqual($0 as? StickerPackError, .notFound)
        }
    }

    func testDefaultPackIsLocalizedByInterfaceLanguage() {
        defer { RedCodeL10n.override = nil }
        let defaultPack = EmojiPack(id: DefaultStickerText.packID, name: "server name")
        // 西语（默认）界面不得出现中文；简体 / 繁體中文界面按各自资源渲染。
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(DefaultStickerText.packName(defaultPack), "Chatly 默认")
        RedCodeL10n.override = .traditionalChinese
        XCTAssertEqual(DefaultStickerText.packName(defaultPack), "Chatly 預設")
        RedCodeL10n.override = .spanish
        let name = DefaultStickerText.packName(defaultPack)
        let label = DefaultStickerText.itemLabel(item("redcode-ok", pack: DefaultStickerText.packID))
        XCTAssertNil(name.range(of: "\\p{Han}", options: .regularExpression))
        XCTAssertNil(label?.range(of: "\\p{Han}", options: .regularExpression))
        RedCodeL10n.override = nil
        XCTAssertEqual(DefaultStickerText.packName(defaultPack), name)
        // 正常版切到英文：默认表情包名随界面语言变化。
        RedCodeL10n.override = .english
        XCTAssertNotEqual(DefaultStickerText.packName(defaultPack), name)
        XCTAssertNil(DefaultStickerText.packName(defaultPack).range(of: "\\p{Han}", options: .regularExpression))
        XCTAssertEqual(DefaultStickerText.packName(pack("other")), "OTHER")
        XCTAssertEqual(DefaultStickerText.itemLabel(item("custom", pack: "p")), "custom")
    }
}

@MainActor
final class StickerStoreControllerTests: XCTestCase {
    private func waitUntil(_ condition: @MainActor () -> Bool, file: StaticString = #filePath, line: UInt = #line) async {
        for _ in 0..<300 {
            if condition() { return }
            try? await Task.sleep(nanoseconds: 5_000_000)
        }
        XCTFail("condition not met", file: file, line: line)
    }

    func testRefreshMarksAddedPacks() async {
        let api = StickerFakeAPI(available: [pack("a"), pack("b")], mine: [pack("b")])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        XCTAssertEqual(controller.entries.map(\.isAdded), [false, true])
    }

    func testToggleAddsThenRemovesAndFlipsState() async {
        let api = StickerFakeAPI(available: [pack("a")], mine: [])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        await controller.toggle(controller.entries[0])
        XCTAssertTrue(controller.entries[0].isAdded)
        let added = await api.added
        XCTAssertEqual(added, ["a"])
        await controller.toggle(controller.entries[0])
        XCTAssertFalse(controller.entries[0].isAdded)
        let removed = await api.removed
        XCTAssertEqual(removed, ["a"])
        XCTAssertTrue(controller.mutatingIDs.isEmpty)
    }

    func testSuiteUsesSuiteEndpoint() async {
        let api = StickerFakeAPI(available: [pack("s", type: .suite)], mine: [])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        await controller.toggle(controller.entries[0])
        let suites = await api.suitesAdded
        let singles = await api.added
        XCTAssertEqual(suites, ["s"])
        XCTAssertTrue(singles.isEmpty)
    }

    func testToggleFailureKeepsStateAndShowsError() async {
        let api = StickerFakeAPI(available: [pack("a")], mine: [])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        await api.setFailure(NetworkFailure(kind: .server, message: "boom"))
        await controller.toggle(controller.entries[0])
        XCTAssertFalse(controller.entries[0].isAdded)
        XCTAssertEqual(controller.errorMessage, "boom")
        XCTAssertTrue(controller.mutatingIDs.isEmpty)
    }

    func testOfflineRefreshShowsLocalizedNetworkMessage() async {
        RedCodeL10n.override = .simplifiedChinese
        defer { RedCodeL10n.override = nil }
        let api = StickerFakeAPI()
        await api.setFailure(NetworkFailure(kind: .offline, message: "The Internet connection appears to be offline."))
        let controller = StickerStoreController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_unstable"))
    }

    func testQueryIsTruncatedAndSearchIsDebounced() async {
        let api = StickerFakeAPI(available: [pack("a")], mine: [])
        await api.setSearchResult([pack("hit")])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" }, debounceNanoseconds: 40_000_000)
        controller.onQueryChange(String(repeating: "x", count: 120))
        XCTAssertEqual(controller.query.count, 80)
        controller.onQueryChange("c")
        controller.onQueryChange("ca")
        controller.onQueryChange("cat")
        await waitUntil { controller.entries.map(\.id) == ["hit"] }
        let searches = await api.searches
        XCTAssertEqual(searches, ["cat"], "连续输入只触发最后一次搜索")
    }

    func testClearingQueryReloadsFullCatalogue() async {
        let api = StickerFakeAPI(available: [pack("a"), pack("b")], mine: [])
        await api.setSearchResult([pack("hit")])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" }, debounceNanoseconds: 5_000_000)
        controller.onQueryChange("q")
        await waitUntil { controller.entries.map(\.id) == ["hit"] }
        controller.onQueryChange("")
        await waitUntil { controller.entries.map(\.id) == ["a", "b"] }
    }

    func testStaleSearchResultDoesNotOverwriteNewerQuery() async {
        let api = StickerFakeAPI(available: [pack("a")], mine: [])
        await api.setSearchResult([pack("old")])
        let controller = StickerStoreController(api: api, tokenProvider: { "t" }, debounceNanoseconds: 1_000_000_000)
        controller.onQueryChange("new")
        await controller.search("old")
        XCTAssertTrue(controller.entries.isEmpty, "查询已变为 new，旧关键词结果应被丢弃")
    }
}

@MainActor
final class MyStickersAndDetailControllerTests: XCTestCase {
    func testMyStickersLoadAndRemove() async {
        let api = StickerFakeAPI(available: [], mine: [pack("a"), pack("b")])
        let controller = MyStickersController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        XCTAssertEqual(controller.packs.map(\.id), ["a", "b"])
        await controller.remove(controller.packs[0])
        XCTAssertEqual(controller.packs.map(\.id), ["b"])
        XCTAssertNotNil(controller.operationMessage)
        XCTAssertTrue(controller.removingIDs.isEmpty)
    }

    func testMyStickersRemoveFailureKeepsPack() async {
        let api = StickerFakeAPI(available: [], mine: [pack("a")])
        let controller = MyStickersController(api: api, tokenProvider: { "t" })
        await controller.refresh()
        await api.setFailure(NetworkFailure(kind: .server, message: "denied"))
        await controller.remove(controller.packs[0])
        XCTAssertEqual(controller.packs.count, 1)
        XCTAssertEqual(controller.errorMessage, "denied")
        XCTAssertNil(controller.operationMessage)
    }

    func testMyStickersWithoutTokenDoesNothing() async {
        let api = StickerFakeAPI(available: [], mine: [pack("a")])
        let controller = MyStickersController(api: api, tokenProvider: { nil })
        await controller.refresh()
        XCTAssertTrue(controller.packs.isEmpty)
    }

    func testDetailAddFlowRefreshesToAddedWithItems() async {
        let packWithItems = pack("a", items: [item("i1", pack: "a")])
        let api = StickerFakeAPI(available: [packWithItems], mine: [])
        let controller = StickerPackDetailController(api: api, packID: "a", tokenProvider: { "t" })
        await controller.refresh()
        XCTAssertEqual(controller.detail?.isAdded, false)
        XCTAssertEqual(controller.detail?.items.count, 0)
        await controller.toggle()
        XCTAssertEqual(controller.detail?.isAdded, true)
        XCTAssertEqual(controller.detail?.items.map(\.id), ["i1"])
        XCTAssertFalse(controller.isMutating)
        await controller.toggle()
        XCTAssertEqual(controller.detail?.isAdded, false)
    }

    func testDetailMissingPackShowsNotFound() async {
        RedCodeL10n.override = .simplifiedChinese
        defer { RedCodeL10n.override = nil }
        let controller = StickerPackDetailController(api: StickerFakeAPI(), packID: "zzz", tokenProvider: { "t" })
        await controller.refresh()
        XCTAssertNil(controller.detail)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("sticker_pack_not_found"))
    }

    func testDetailToggleFailureKeepsDetailAndSurfacesError() async {
        let api = StickerFakeAPI(available: [pack("a")], mine: [])
        let controller = StickerPackDetailController(api: api, packID: "a", tokenProvider: { "t" })
        await controller.refresh()
        await api.setFailure(NetworkFailure(kind: .server, message: "nope"))
        await controller.toggle()
        XCTAssertEqual(controller.errorMessage, "nope")
        XCTAssertNotNil(controller.detail)
        XCTAssertFalse(controller.isMutating)
    }
}
