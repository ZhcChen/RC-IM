import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 019 FR-031：自动下载矩阵作用于聊天气泡（`AttachmentAutoDownloadDecision`）。
@MainActor
final class AttachmentAutoDownloadTests: XCTestCase {
    private let mediaParts: [(ChatMessageType, AutoDownloadMedia)] = [
        (.image, .image), (.video, .video), (.file, .file), (.audio, .voice),
    ]

    private func decide(
        _ type: ChatMessageType,
        size: Int64? = 1_000,
        hasThumbnail: Bool = false,
        isSticker: Bool = false,
        chat: AutoDownloadChatKind? = .privateChat,
        network: AutoDownloadNetwork? = .wifi,
        policy: AutoDownloadPolicy = .default,
        master: Bool = true
    ) -> Bool {
        AttachmentAutoDownloadDecision.shouldDownloadOriginal(
            partType: type, size: size, hasThumbnail: hasThumbnail, isSticker: isSticker,
            chat: chat, network: network, policy: policy, masterEnabled: master
        )
    }

    func testEveryMatrixCellControlsExactlyItsOwnCombination() {
        let empty = AutoDownloadPolicy(enabled: [], maxFileBytes: nil)
        for network in AutoDownloadNetwork.allCases {
            for chat in AutoDownloadChatKind.allCases {
                for (type, media) in mediaParts {
                    let only = empty.setting(network, chat, media, true)
                    for otherNetwork in AutoDownloadNetwork.allCases {
                        for otherChat in AutoDownloadChatKind.allCases {
                            for (otherType, otherMedia) in mediaParts {
                                let expected = otherNetwork == network && otherChat == chat && otherMedia == media
                                XCTAssertEqual(
                                    decide(otherType, chat: otherChat, network: otherNetwork, policy: only),
                                    expected,
                                    "开 \(network).\(chat).\(media)，判 \(otherNetwork).\(otherChat).\(otherMedia)"
                                )
                            }
                        }
                    }
                    _ = type
                }
            }
        }
    }

    func testDefaultPolicyWifiAllCellularOnlyImageAndVoice() {
        for chat in AutoDownloadChatKind.allCases {
            for (type, _) in mediaParts {
                XCTAssertTrue(decide(type, chat: chat, network: .wifi), "Wi‑Fi 默认全部 \(type)")
            }
            XCTAssertTrue(decide(.image, chat: chat, network: .cellular))
            XCTAssertTrue(decide(.audio, chat: chat, network: .cellular))
            XCTAssertFalse(decide(.video, chat: chat, network: .cellular))
            XCTAssertFalse(decide(.file, chat: chat, network: .cellular))
        }
    }

    func testSizeLimitAppliesToFileAndVideoOnly() {
        let limit: Int64 = 15_728_640
        XCTAssertTrue(decide(.file, size: limit))
        XCTAssertFalse(decide(.file, size: limit + 1))
        XCTAssertFalse(decide(.video, size: limit + 1))
        XCTAssertTrue(decide(.image, size: limit * 10), "图片不受上限")
        XCTAssertTrue(decide(.audio, size: limit * 10), "语音不受上限")
        XCTAssertFalse(decide(.file, size: nil), "文件大小未知不自动下载")
        XCTAssertFalse(decide(.video, size: nil), "视频大小未知不自动下载")
        XCTAssertTrue(decide(.image, size: nil), "图片大小未知仍按矩阵")
        XCTAssertTrue(decide(.audio, size: nil), "语音大小未知仍按矩阵")
        var unlimited = AutoDownloadPolicy.default
        unlimited.maxFileBytes = nil
        XCTAssertTrue(decide(.video, size: 1_000_000_000, policy: unlimited))
    }

    func testMasterSwitchOffBlocksEverythingIncludingLegacyAndStickers() {
        for (type, _) in mediaParts {
            XCTAssertFalse(decide(type, master: false))
        }
        XCTAssertFalse(decide(.image, chat: nil, master: false))
        XCTAssertFalse(decide(.image, isSticker: true, master: false))
    }

    func testOfflineOrUnknownNetworkDoesNotDownload() {
        for (type, _) in mediaParts {
            XCTAssertFalse(decide(type, network: nil))
        }
    }

    func testNonAttachmentTypesNeverDownload() {
        XCTAssertFalse(decide(.text))
    }

    func testOutsideChatKeepsLegacyImageOnlyBehaviour() {
        XCTAssertTrue(decide(.image, chat: nil))
        XCTAssertFalse(decide(.image, hasThumbnail: true, chat: nil), "有缩略图只用缩略图")
        XCTAssertFalse(decide(.video, chat: nil))
        XCTAssertFalse(decide(.file, chat: nil))
        XCTAssertFalse(decide(.audio, chat: nil))
    }

    func testStickersIgnoreMatrixAndUseThumbnailWhenPresent() {
        let empty = AutoDownloadPolicy(enabled: [], maxFileBytes: nil)
        XCTAssertTrue(decide(.image, isSticker: true, network: .cellular, policy: empty))
        XCTAssertFalse(decide(.image, hasThumbnail: true, isSticker: true))
    }

    func testThumbnailedMediaStillPrefetchesOriginalInChat() {
        XCTAssertTrue(decide(.image, hasThumbnail: true))
        XCTAssertTrue(decide(.video, hasThumbnail: true))
        XCTAssertFalse(decide(.video, hasThumbnail: true, network: .cellular))
    }

    func testNetworkClassification() {
        XCTAssertEqual(
            AutoDownloadNetwork.classify(satisfied: true, isExpensive: false, isConstrained: true, usesCellular: false),
            .cellular, "低数据模式按移动网络"
        )
        XCTAssertNil(AutoDownloadNetwork.classify(satisfied: false, isExpensive: false, usesCellular: false))
        XCTAssertEqual(AutoDownloadNetwork.classify(satisfied: true, isExpensive: false, usesCellular: false), .wifi)
        XCTAssertEqual(AutoDownloadNetwork.classify(satisfied: true, isExpensive: true, usesCellular: false), .cellular, "个人热点按计费")
        XCTAssertEqual(AutoDownloadNetwork.classify(satisfied: true, isExpensive: false, usesCellular: true), .cellular)
    }

    func testCellularToWifiSwitchFlipsDecision() {
        let status = AutoDownloadNetworkStatus(initial: .cellular, startMonitoring: false)
        XCTAssertFalse(decide(.video, network: status.current))
        status.update(.wifi)
        XCTAssertTrue(decide(.video, network: status.current), "切到 Wi‑Fi 后补下")
        status.update(.cellular)
        XCTAssertFalse(decide(.video, network: status.current), "切回蜂窝后不再自动下载")
        status.update(nil)
        XCTAssertFalse(decide(.image, network: status.current))
    }

    func testSettingsChangesReachBubbleStateAndMasterSwitch() throws {
        let suite = "auto-download-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(suite)
        defer { try? FileManager.default.removeItem(at: directory) }
        let cache = AttachmentFileCache(rootURL: directory)
        let preferences = ChatMediaPreferences(defaults: defaults)
        let state = AutoDownloadPolicyState(store: AutoDownloadPolicyStore(defaults: defaults))
        let controller = StorageUsageController(
            attachmentCache: cache,
            store: AutoDownloadPolicyStore(defaults: defaults),
            mediaPreferences: preferences,
            policyState: state
        )
        XCTAssertEqual(state.policy, .default)

        controller.setAutoDownload(.wifi, .group, .video, false)
        XCTAssertFalse(decide(.video, chat: .group, policy: state.policy, master: preferences.autoDownloadMedia))
        XCTAssertTrue(decide(.video, chat: .privateChat, policy: state.policy, master: preferences.autoDownloadMedia))

        // 矩阵全关：总开关同步关闭，气泡全部不自动下载。
        for network in AutoDownloadNetwork.allCases {
            for chat in AutoDownloadChatKind.allCases {
                for media in AutoDownloadMedia.allCases {
                    controller.setAutoDownload(network, chat, media, false)
                }
            }
        }
        XCTAssertTrue(state.policy.enabled.isEmpty)
        XCTAssertFalse(preferences.autoDownloadMedia)
        XCTAssertFalse(decide(.image, chat: nil, policy: state.policy, master: preferences.autoDownloadMedia))

        controller.resetAutoDownload()
        XCTAssertEqual(state.policy, .default)
        XCTAssertTrue(preferences.autoDownloadMedia)
        XCTAssertTrue(decide(.file, policy: state.policy, master: preferences.autoDownloadMedia))
    }

    func testNetworkStatusDefaultsToUnknownUntilFirstPathUpdate() {
        let status = AutoDownloadNetworkStatus(startMonitoring: false)
        XCTAssertNil(status.current, "冷启动未知网络：不按 Wi‑Fi 规则下载")
        XCTAssertFalse(decide(.video, network: status.current))
    }

    // MARK: - 气泡加载状态（AttachmentLoadState）

    func testLoadStateKeepsLoadedFilesWhenDecisionFlipsForSameAttachment() {
        var state = AttachmentLoadState()
        XCTAssertTrue(state.begin(attachmentID: "k1|t1"))
        state.cachedFileURL = URL(fileURLWithPath: "/tmp/a")
        state.thumbnailURL = URL(fileURLWithPath: "/tmp/t")
        XCTAssertFalse(state.begin(attachmentID: "k1|t1"), "同一附件重跑（网络/矩阵翻转）不清空")
        XCTAssertNotNil(state.cachedFileURL)
        XCTAssertNotNil(state.thumbnailURL)
        XCTAssertFalse(state.needsOriginal(shouldAutoDownload: true), "已有原文件不再下载")
        XCTAssertFalse(state.needsThumbnail(hasThumbnailKey: true))

        XCTAssertTrue(state.begin(attachmentID: "k2|"), "换了附件才清空")
        XCTAssertNil(state.cachedFileURL)
        XCTAssertNil(state.thumbnailURL)
        XCTAssertNil(state.thumbnailError)
        XCTAssertTrue(state.needsOriginal(shouldAutoDownload: true))
        XCTAssertFalse(state.needsOriginal(shouldAutoDownload: false))
        XCTAssertFalse(state.needsThumbnail(hasThumbnailKey: false))
    }

    func testDownloadBlockedBadge() {
        XCTAssertTrue(AttachmentLoadState.isDownloadBlocked(hasThumbnailKey: false, shouldAutoDownload: false, hasCachedFile: false))
        XCTAssertFalse(AttachmentLoadState.isDownloadBlocked(hasThumbnailKey: true, shouldAutoDownload: false, hasCachedFile: false))
        XCTAssertFalse(AttachmentLoadState.isDownloadBlocked(hasThumbnailKey: false, shouldAutoDownload: true, hasCachedFile: false))
        XCTAssertFalse(AttachmentLoadState.isDownloadBlocked(hasThumbnailKey: false, shouldAutoDownload: false, hasCachedFile: true))
    }

    func testCancelledDownloadIsNotReported() {
        XCTAssertFalse(AttachmentLoadState.shouldReport(CancellationError(), taskCancelled: false))
        XCTAssertFalse(AttachmentLoadState.shouldReport(URLError(.timedOut), taskCancelled: true))
        XCTAssertTrue(AttachmentLoadState.shouldReport(URLError(.timedOut), taskCancelled: false))
    }

    // MARK: - 共享下载器（AttachmentDownloadCoordinator）

    func testConcurrentRequestsForSameKeyShareOneDownload() async throws {
        let coordinator = AttachmentDownloadCoordinator(maxConcurrent: 3)
        let gate = DownloadGate()
        let url = URL(fileURLWithPath: "/tmp/same")
        async let a = coordinator.fetch(key: "k") { try await gate.run(url) }
        async let b = coordinator.fetch(key: "k") { try await gate.run(url) }
        async let c = coordinator.fetch(key: "k") { try await gate.run(url) }
        try await waitFor { await gate.calls() == 1 }
        await gate.openAll()
        let results = try await [a, b, c]
        XCTAssertEqual(results, [url, url, url])
        let calls = await gate.calls()
        XCTAssertEqual(calls, 1, "点击、预览与自动下载复用在途任务")
        XCTAssertEqual(coordinator.statsForTests().inFlight, 0)
    }

    func testConcurrencyIsCapped() async throws {
        let coordinator = AttachmentDownloadCoordinator(maxConcurrent: 2)
        let gate = DownloadGate()
        let tasks = (0..<5).map { index in
            Task { try await coordinator.fetch(key: "k\(index)") { try await gate.run(URL(fileURLWithPath: "/tmp/\(index)")) } }
        }
        try await waitFor { await gate.calls() == 2 }
        try await Task.sleep(nanoseconds: 100_000_000)
        let callsWhileBlocked = await gate.calls()
        XCTAssertEqual(callsWhileBlocked, 2, "超出上限的排队等待")
        await gate.openAll()
        for task in tasks { _ = try await task.value }
        let stats = coordinator.statsForTests()
        XCTAssertEqual(stats.peakRunning, 2)
        XCTAssertEqual(stats.started, 5)
    }

    func testCancelledQueuedRequestDoesNotDownloadAndReleasesSlot() async throws {
        let coordinator = AttachmentDownloadCoordinator(maxConcurrent: 1)
        let gate = DownloadGate()
        let first = Task { try await coordinator.fetch(key: "a") { try await gate.run(URL(fileURLWithPath: "/tmp/a")) } }
        try await waitFor { await gate.calls() == 1 }
        let queued = Task { try await coordinator.fetch(key: "b") { try await gate.run(URL(fileURLWithPath: "/tmp/b")) } }
        let third = Task { try await coordinator.fetch(key: "c") { try await gate.run(URL(fileURLWithPath: "/tmp/c")) } }
        try await Task.sleep(nanoseconds: 50_000_000)
        queued.cancel()
        try await Task.sleep(nanoseconds: 50_000_000)
        await gate.openAll()
        _ = try await first.value
        let thirdURL = try await third.value
        XCTAssertEqual(thirdURL, URL(fileURLWithPath: "/tmp/c"), "被取消的排队者让出名额，后面的不会卡死")
        do {
            _ = try await queued.value
            XCTFail("被取消的排队请求应抛出取消")
        } catch {}
        let keys = await gate.keys()
        XCTAssertFalse(keys.contains("/tmp/b"), "所有等待者都离开后不再下载")
    }

    func testOneWaiterCancellingDoesNotCancelSharedDownload() async throws {
        let coordinator = AttachmentDownloadCoordinator(maxConcurrent: 3)
        let gate = DownloadGate()
        let url = URL(fileURLWithPath: "/tmp/shared")
        let leaving = Task { try await coordinator.fetch(key: "k") { try await gate.run(url) } }
        let staying = Task { try await coordinator.fetch(key: "k") { try await gate.run(url) } }
        try await waitFor { await gate.calls() == 1 }
        leaving.cancel()
        try await Task.sleep(nanoseconds: 50_000_000)
        await gate.openAll()
        let result = try await staying.value
        XCTAssertEqual(result, url, "还有等待者时下载继续")
    }

    func testLastWaiterCancellingCancelsDownload() async throws {
        let coordinator = AttachmentDownloadCoordinator(maxConcurrent: 3)
        let gate = DownloadGate()
        let only = Task { try await coordinator.fetch(key: "k") { try await gate.run(URL(fileURLWithPath: "/tmp/k")) } }
        try await waitFor { await gate.calls() == 1 }
        only.cancel()
        try await waitFor { coordinator.statsForTests().inFlight == 0 }
        await gate.openAll()
        do {
            _ = try await only.value
            XCTFail("唯一等待者离开（气泡离屏）后下载应被取消")
        } catch {
            XCTAssertTrue(error is CancellationError)
        }
    }
}

/// 可控下载替身：`run` 挂起直到 `openAll`。
private actor DownloadGate {
    private var started: [String] = []
    private var open = false
    private var waiting: [CheckedContinuation<Void, Never>] = []

    /// 放行后若所在任务已被取消则抛出取消（模拟真实下载响应取消）。
    func run(_ url: URL) async throws -> URL {
        started.append(url.path)
        if !open {
            await withCheckedContinuation { waiting.append($0) }
        }
        try Task.checkCancellation()
        return url
    }

    func openAll() {
        open = true
        waiting.forEach { $0.resume() }
        waiting.removeAll()
    }

    func calls() -> Int { started.count }
    func keys() -> [String] { started }
}

@MainActor
private func waitFor(timeout: TimeInterval = 3, _ predicate: () async -> Bool) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if await predicate() { return }
        try await Task.sleep(nanoseconds: 10_000_000)
    }
    XCTFail("条件未在超时前满足")
}
