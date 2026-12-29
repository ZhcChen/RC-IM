import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 011 T027 2b（iOS）：贴纸发送与无气泡判定、会话列表 / 引用摘要、链接检测与 resolve 降级、预览卡片字段缺省、
/// 已读名单排除发送者、录音锁定。
@MainActor
final class V4ChatContentTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = .spanish
    }

    override func tearDown() async throws {
        RedCodeL10n.override = nil
    }

    // MARK: 贴纸：无气泡判定与摘要

    private func stickerMessage(parts: Int = 1, sticker: Bool = true, content: String = "[Sticker]") -> ChatMessage {
        ChatMessage(
            id: "s1", roomID: "r", senderID: "u2", senderName: "Ana", content: content, messageType: parts == 1 ? .image : .mixed,
            timestamp: Date(),
            parts: (0..<parts).map { index in
                ChatMessagePart(
                    position: index, partType: .image,
                    attachment: ChatMessageAttachment(key: "messages/r/\(index).png", mimeType: "image/png", width: 512, height: 512),
                    extra: sticker ? ChatMessagePart.Extra(pollID: nil, sticker: ChatStickerRef(packID: "p", itemID: "i")) : nil
                )
            }
        )
    }

    /// 反馈：点图片回复时输入框上方引用条显示中文“[图片]”；占位摘要（含图文“文字 [图片]”）要随界面语言本地化。
    func testChatMessagePreviewLocalizesPlaceholderSummary() {
        RedCodeL10n.override = .spanish
        defer { RedCodeL10n.override = nil }
        XCTAssertEqual(stickerMessage(sticker: false, content: "[图片]").previewText, "[Imagen]")
        XCTAssertEqual(stickerMessage(sticker: false, content: "1111 [图片]").previewText, "1111 [Imagen]")
        XCTAssertEqual(stickerMessage(sticker: false, content: "hola").previewText, "hola")
    }

    func testStickerMessagesRenderWithoutBubble() {
        XCTAssertEqual(V4BubbleKind.resolve(stickerMessage()), .sticker)
        XCTAssertTrue(V4BubbleKind.sticker.isBubbleless)
        XCTAssertFalse(V4BubbleKind.sticker.isMedia)
        XCTAssertEqual(V4BubbleKind.resolve(stickerMessage(sticker: false, content: "[图片]")), .media(count: 1), "普通图片仍是图片气泡")
        XCTAssertEqual(V4BubbleKind.resolve(stickerMessage(parts: 2)), .media(count: 2), "多张图不按贴纸画")
        var deleted = stickerMessage()
        deleted = deleted.replacingDeleted()
        XCTAssertEqual(V4BubbleKind.resolve(deleted), .recalled(byAdmin: false))
        XCTAssertEqual(V4MessageText.visibleText(stickerMessage()), "", "服务端占位 [Sticker] 不当正文显示")
    }

    func testStickerSummaryLocalizedInListQuoteAndComposerBar() {
        XCTAssertEqual(RedCodeUserText.localizedSummary("[Sticker]"), "[Sticker]")
        RedCodeL10n.override = .russian
        XCTAssertEqual(RedCodeUserText.localizedSummary("[Sticker]"), "[Стикер]")
        RedCodeL10n.override = .spanish
        let preview = ChatMessagePreview(id: "s1", content: "[Sticker]", messageType: .image, createdAt: nil,
                                         senderID: "u2", senderUsername: "ana", senderNickname: "Ana")
        let chat = ChatSummary(roomID: "r", displayName: "Ana", roomType: .privateChat, unreadCount: 0,
                               lastMessageID: "s1", lastMessage: preview, lastMessagePreview: "[Sticker]", lastMessageAt: Date())
        let row = V4ChatRowModel(chat: chat, context: V4ChatRowModel.Context(currentUserID: "me", remarks: [:]))
        XCTAssertEqual(row.previewKind, .sticker)
        XCTAssertEqual(row.previewKind?.iconName, "sticker")
        XCTAssertEqual(row.previewText, "Sticker")
        let image = ChatMessagePreview(id: "s1", content: "[图片]", messageType: .image, createdAt: nil, senderID: "u2", senderUsername: "ana")
        XCTAssertEqual(V4ChatRowModel.kind(for: image, preview: "[图片]"), .image)
        // 引用与输入栏引用条。
        let quote = ChatMessageQuote(id: "s1", roomID: "r", senderID: "u2", senderName: "Ana", content: "[Sticker]", messageType: .image)
        XCTAssertEqual(quote.previewText, "[Sticker]")
        RedCodeL10n.override = .russian
        XCTAssertEqual(stickerMessage().previewText, "[Стикер]")
        XCTAssertEqual(quote.previewText, "[Стикер]")
    }

    /// 011 T032：服务端贴纸正文改为与普通图片相同的 `[图片]`；会话列表按 `last_message.is_sticker`、引用按部件 `extra.sticker` 识别，
    /// 早期正文 `[Sticker]` 继续兼容；v3 服务端（无 `is_sticker`）的普通图片仍按图片。
    func testStickerDetectedFromIsStickerFlagAndQuoteExtraNotContent() throws {
        let decoder = JSONDecoder()
        let flagged = try decoder.decode(ChatSummary.self, from: Data("""
        {"room_id":"r","name":"G","room_type":"group","last_message":{"id":"s1","content":"[图片]","message_type":"image",
         "sender_id":"u2","sender_username":"ana","sender_nickname":"Ana","is_sticker":true}}
        """.utf8))
        XCTAssertEqual(flagged.lastMessage?.isSticker, true)
        XCTAssertEqual(flagged.lastMessagePreview, "[Sticker]")
        let flaggedRow = V4ChatRowModel(chat: flagged, context: V4ChatRowModel.Context(currentUserID: "me", remarks: [:]))
        XCTAssertEqual(flaggedRow.previewKind, .sticker)
        XCTAssertEqual(flaggedRow.previewText, "Sticker")

        let plain = try decoder.decode(ChatSummary.self, from: Data("""
        {"room_id":"r","name":"G","room_type":"group","last_message":{"id":"i1","content":"[图片]","message_type":"image","sender_id":"u2"}}
        """.utf8))
        XCTAssertEqual(plain.lastMessage?.isSticker, false)
        let plainRow = V4ChatRowModel(chat: plain, context: V4ChatRowModel.Context(currentUserID: "me", remarks: [:]))
        XCTAssertEqual(plainRow.previewKind, .image)
        XCTAssertEqual(plainRow.previewText, "Imagen")

        // 类型不对的 is_sticker 忽略；早期正文 `[Sticker]` 仍是贴纸。
        let badFlag = try decoder.decode(ChatMessagePreview.self, from: Data("""
        {"id":"i2","content":"[图片]","message_type":"image","is_sticker":"yes"}
        """.utf8))
        XCTAssertFalse(badFlag.isSticker)
        let legacy = try decoder.decode(ChatMessagePreview.self, from: Data("""
        {"id":"s0","content":"[Sticker]","message_type":"image"}
        """.utf8))
        XCTAssertTrue(legacy.isSticker)

        // 实时消息更新会话行：贴纸（正文 `[图片]`）的预览对象带上贴纸标记，行图标仍是贴纸。
        let live = stickerMessage(content: "[图片]")
        XCTAssertEqual(V4MessageText.visibleText(live), "", "`[图片]` 占位不当正文显示")
        XCTAssertEqual(live.previewText, "[Sticker]")

        // 引用：服务端 quoted_message 正文 `[图片]` + 部件 extra.sticker → 贴纸；普通图片引用仍是图片。
        let reply = try decoder.decode(ChatMessage.self, from: Data("""
        {"id":"m3","room_id":"r","sender_id":"u","content":"jaja","message_type":"text","created_at":"2026-11-21T00:00:00Z",
         "quoted_message":{"id":"s1","room_id":"r","sender_id":"u2","content":"[图片]","message_type":"image",
           "parts":[{"position":0,"part_type":"image","attachment":{"key":"messages/r/s.webp"},
                     "extra":{"sticker":{"pack_id":"0b8a3c1e-7d2f-4c55-9a61-3f0e2d1c4b5a","item_id":"9f1e2d3c-4b5a-4c69-8d7e-6f5a4b3c2d1e"}}}]}}
        """.utf8))
        XCTAssertEqual(reply.quotedMessage?.isSticker, true)
        XCTAssertEqual(reply.quotedMessage?.previewText, "[Sticker]")
        let imageQuote = ChatMessageQuote(id: "i1", roomID: "r", senderID: "u2", senderName: "Ana", content: "[图片]", messageType: .image,
                                          parts: [ChatMessagePart(position: 0, partType: .image, attachment: ChatMessageAttachment(key: "messages/r/i.png"))])
        XCTAssertEqual(imageQuote.previewText, "[Imagen]")
        // 本地引用（回复自己缓存里的贴纸）。
        XCTAssertEqual(live.asQuote.previewText, "[Sticker]")
        RedCodeL10n.override = .russian
        XCTAssertEqual(reply.quotedMessage?.previewText, "[Стикер]")
        RedCodeL10n.override = .spanish
    }

    func testStickerPanelModelGroupsRecentsAndPacks() {
        let items = [EmojiItem(id: "i1", packID: "p1", imageURL: ""), EmojiItem(id: "i2", packID: "p1", imageURL: "")]
        let packs = [
            EmojiPack(id: "p1", name: "Gatos", items: items),
            EmojiPack(id: "p2", name: "Vacío"),
            EmojiPack(id: "p3", name: "Sin pack id", items: [EmojiItem(id: "i9", packID: "", imageURL: "")]),
        ]
        let model = V4StickerPanelModel(packs: packs, recentKeys: ["p1/i2", "gone/x", "p3/i9", "p1/i1"])
        XCTAssertEqual(model.recent.map(\.id), ["i2", "i9", "i1"], "已移除的贴纸包跳过")
        XCTAssertEqual(model.packs.map(\.id), ["p1", "p3"], "空包不显示")
        XCTAssertFalse(model.isEmpty)
        XCTAssertTrue(V4StickerPanelModel(packs: [EmojiPack(id: "p2", name: "x")], recentKeys: []).isEmpty)
        XCTAssertEqual(V4StickerPanelModel.stickerRef(for: items[0], in: packs), ChatStickerRef(packID: "p1", itemID: "i1"))
        XCTAssertEqual(V4StickerPanelModel.stickerRef(for: packs[2].items[0], in: packs), ChatStickerRef(packID: "p3", itemID: "i9"), "缺 pack_id 时用所在包")
        XCTAssertNil(V4StickerPanelModel.stickerRef(for: EmojiItem(id: "z", packID: "", imageURL: ""), in: packs))
    }

    // MARK: 贴纸：发送

    private func stickerFile() throws -> PreparedUploadFile {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("sticker-\(UUID().uuidString).png")
        // 1×1 PNG。
        let png = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==")!
        try png.write(to: url)
        return try MediaUploadPreparer.prepareFile(at: url, kind: .image, fileName: "sticker.png", contentType: "image/png", width: 1, height: 1)
    }

    private func makeController(_ api: StickerSendAPI) async throws -> ChatDetailController {
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: MockMediaAPIService(),
            messageRuntime: { MessageRuntimeSettings() }
        )
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        return controller
    }

    func testStickerSendCarriesExtraAndPendingBubbleIsSticker() async throws {
        let api = StickerSendAPI(outcomes: [.ok])
        let controller = try await makeController(api)
        let ref = ChatStickerRef(packID: "p1", itemID: "i1")
        let sent = try await controller.sendPreparedMedia(files: [stickerFile()], token: "token", currentUserID: "u1", sticker: ref)
        XCTAssertNotNil(sent)
        let calls = await api.richCalls
        XCTAssertEqual(calls.count, 1)
        XCTAssertEqual(calls[0].parts.map(\.type), [.image])
        XCTAssertEqual(calls[0].parts[0].sticker, ref)
        XCTAssertNil(calls[0].content, "贴纸不带说明文字")
    }

    func testStickerRejectedByServerFallsBackToPlainImage() async throws {
        for status in [400, 403] {
            let api = StickerSendAPI(outcomes: [.http(status), .ok])
            let controller = try await makeController(api)
            _ = try await controller.sendPreparedMedia(
                files: [stickerFile()], token: "token", currentUserID: "u1", sticker: ChatStickerRef(packID: "p1", itemID: "i1")
            )
            let calls = await api.richCalls
            XCTAssertEqual(calls.count, 2, "\(status)")
            XCTAssertNotNil(calls[0].parts[0].sticker)
            XCTAssertNil(calls[1].parts[0].sticker, "按普通图片重发")
            XCTAssertEqual(calls[1].parts[0].key, calls[0].parts[0].key, "不重新上传")
        }
        // 其它错误（5xx）不降级，消息保留为失败可重试。
        let api = StickerSendAPI(outcomes: [.http(500)])
        let controller = try await makeController(api)
        _ = try? await controller.sendPreparedMedia(
            files: [stickerFile()], token: "token", currentUserID: "u1", sticker: ChatStickerRef(packID: "p1", itemID: "i1")
        )
        let calls = await api.richCalls
        XCTAssertEqual(calls.count, 1)
        XCTAssertEqual(controller.messages.first?.status, .failed)
        XCTAssertTrue(controller.messages.first?.isSticker ?? false, "失败的本地贴纸仍按贴纸画")
    }

    func testStickerIgnoredWhenNotSingleImage() async throws {
        let api = StickerSendAPI(outcomes: [.ok])
        let controller = try await makeController(api)
        _ = try await controller.sendPreparedMedia(
            files: [stickerFile()], caption: "hola", token: "token", currentUserID: "u1", sticker: ChatStickerRef(packID: "p", itemID: "i")
        )
        let calls = await api.richCalls
        XCTAssertNil(calls.first?.parts.first { $0.type == .image }?.sticker, "带说明文字不是贴纸消息")
    }

    func testTextWithLinkPreviewTokenUsesTextPart() async throws {
        let api = StickerSendAPI(outcomes: [.ok, .ok])
        let controller = try await makeController(api)
        _ = try await controller.sendText("mira https://a.com", token: "token", currentUserID: "u1", linkPreviewToken: "h.1.s")
        let calls = await api.richCalls
        XCTAssertEqual(calls.count, 1)
        XCTAssertNil(calls[0].content)
        XCTAssertEqual(calls[0].parts, [.text("mira https://a.com", linkPreviewToken: "h.1.s")])
        _ = try await controller.sendText("sin enlace", token: "token", currentUserID: "u1")
        let texts = await api.textCalls
        XCTAssertEqual(texts, ["sin enlace"], "没有 token 走原来的纯文本接口")
    }

    // MARK: 链接检测与 resolve

    func testLinkDetectorFindsFirstURL() {
        XCTAssertEqual(V4LinkDetector.firstURL(in: "mira www.67mall.com/x y https://b.com"), "https://www.67mall.com/x")
        XCTAssertEqual(V4LinkDetector.firstURL(in: "https://a.com/p?q=1."), "https://a.com/p?q=1")
        XCTAssertNil(V4LinkDetector.firstURL(in: "correo ana@a.com y 5512345678"))
        XCTAssertNil(V4LinkDetector.firstURL(in: ""))
    }

    private func draft(_ api: LinkPreviewStub?, enabled: Bool = true) -> V4LinkPreviewDraftController {
        V4LinkPreviewDraftController(api: api, isEnabled: { enabled }, debounceNanoseconds: 0)
    }

    func testResolveShowsPreviewAndProvidesToken() async {
        let api = LinkPreviewStub(result: .success(LinkPreviewResolution(status: .ok, url: "https://a.com/x", title: "A", previewToken: "tok")))
        let controller = draft(api)
        controller.textChanged("mira https://a.com/x", token: "t")
        await controller.waitForPending()
        XCTAssertEqual(controller.resolution?.title, "A")
        XCTAssertEqual(controller.tokenForSending(text: "mira https://a.com/x"), "tok")
        XCTAssertNil(controller.tokenForSending(text: "ya no hay enlace"), "正文去掉网址就不带")
        // 同一网址不重复请求（含缓存）。
        controller.textChanged("mira https://a.com/x !", token: "t")
        controller.textChanged("", token: "t")
        controller.textChanged("otra vez https://a.com/x", token: "t")
        await controller.waitForPending()
        let count = await api.calls
        XCTAssertEqual(count, 1)
        XCTAssertNotNil(controller.resolution)
    }

    func testDismissDropsPreviewForThisDraft() async {
        let api = LinkPreviewStub(result: .success(LinkPreviewResolution(status: .ok, url: "https://a.com", title: "A", previewToken: "tok")))
        let controller = draft(api)
        controller.textChanged("https://a.com", token: "t")
        await controller.waitForPending()
        controller.dismiss()
        XCTAssertNil(controller.resolution)
        XCTAssertNil(controller.tokenForSending(text: "https://a.com"))
        controller.textChanged("https://a.com más texto", token: "t")
        XCTAssertNil(controller.resolution, "关掉后同一草稿不再出现")
        controller.reset()
        controller.textChanged("https://a.com", token: "t")
        await controller.waitForPending()
        XCTAssertNotNil(controller.resolution, "发送后新草稿重新显示")
    }

    func testResolveDegradesSilently() async {
        // v3 服务端：404 → 本次运行不再请求。
        let missing = LinkPreviewStub(result: .failure(NetworkFailure(kind: .notFound, message: "nf", statusCode: 404)))
        let v3 = draft(missing)
        v3.textChanged("https://a.com", token: "t")
        await v3.waitForPending()
        XCTAssertTrue(v3.isUnsupported)
        XCTAssertNil(v3.resolution)
        v3.textChanged("https://b.com", token: "t")
        await v3.waitForPending()
        let v3Calls = await missing.calls
        XCTAssertEqual(v3Calls, 1)

        // 网络失败 / 限流：不显示、不降级为不支持。
        let failing = LinkPreviewStub(result: .failure(NetworkFailure(kind: .unknown, message: "429", statusCode: 429)))
        let flaky = draft(failing)
        flaky.textChanged("https://a.com", token: "t")
        await flaky.waitForPending()
        XCTAssertNil(flaky.resolution)
        XCTAssertFalse(flaky.isUnsupported)
        XCTAssertEqual(flaky.state, V4LinkPreviewDraftController.State.idle)

        // 抓取失败 / 内网：不显示。
        for status in [LinkPreviewResolution.Status.failed, .blocked, .noPreview] {
            let controller = draft(LinkPreviewStub(result: .success(LinkPreviewResolution(status: status, url: "https://a.com"))))
            controller.textChanged("https://a.com", token: "t")
            await controller.waitForPending()
            XCTAssertNil(controller.resolution, "\(status)")
        }

        // 本机开关关闭：不请求。
        let api = LinkPreviewStub(result: .success(LinkPreviewResolution(status: .ok, url: "https://a.com", title: "A", previewToken: "tok")))
        let off = draft(api, enabled: false)
        off.textChanged("https://a.com", token: "t")
        await off.waitForPending()
        let offCalls = await api.calls
        XCTAssertEqual(offCalls, 0)
        XCTAssertNil(off.tokenForSending(text: "https://a.com"))

        // 未注入接口按不支持处理。
        XCTAssertTrue(draft(nil).isUnsupported)
    }

    func testPreviewCardContentAndDisplaySwitch() {
        let snapshot = ChatLinkPreviewSnapshot(url: "https://www.67mall.com/p", title: "Lluvia de sobres", description: nil, siteName: nil)
        let message = ChatMessage(
            id: "m", roomID: "r", senderID: "u", senderName: "U", content: "https://www.67mall.com/p", timestamp: Date(),
            parts: [ChatMessagePart(position: 0, partType: .text, text: "https://www.67mall.com/p",
                                    extra: ChatMessagePart.Extra(pollID: nil, linkPreview: snapshot))]
        )
        let content = V4LinkPreviewContent.displayable(message, enabled: true)
        XCTAssertEqual(content?.siteLabel, "67mall.com", "没有站点名用主机名")
        XCTAssertNil(content?.description)
        XCTAssertFalse(content?.prefersLargeImage ?? true)
        XCTAssertNil(V4LinkPreviewContent.displayable(message, enabled: false), "开关关闭只显示链接")
        let empty = ChatMessage(id: "m", roomID: "r", senderID: "u", senderName: "U", content: "x", timestamp: Date(),
                                parts: [ChatMessagePart(position: 0, partType: .text, text: "x",
                                                        extra: ChatMessagePart.Extra(pollID: nil, linkPreview: ChatLinkPreviewSnapshot(url: "https://a.com")))])
        XCTAssertNil(V4LinkPreviewContent.displayable(empty, enabled: true), "没有标题 / 描述 / 站点名不画")
        XCTAssertEqual(V4BubbleKind.resolve(message), .text)
        XCTAssertEqual(V4LinkPreviewMetrics.cardWidth(contentWidth: 390), (390 - 20) * 0.78 - 20, accuracy: 0.01)
        XCTAssertEqual(V4LinkPreviewMetrics.cardWidth(contentWidth: 800), 280, "宽屏最多 280")

    }

    func testImageStoreCachesSignedURLAndDegradesOn404() async {
        let api = LinkPreviewStub(result: .failure(NetworkFailure(kind: .unknown, message: "")), imageURL: URL(string: "https://cos/x.jpg")!)
        let downloads = Counter()
        let store = V4LinkPreviewImageStore(api: api, download: { _ in await downloads.increment(); return Data([1, 2, 3]) })
        let first = await store.image(for: "link_previews/ab/x.jpg", token: "t")
        XCTAssertEqual(first, Data([1, 2, 3]))
        XCTAssertEqual(store.cachedImage(for: "link_previews/ab/x.jpg"), Data([1, 2, 3]))
        _ = await store.image(for: "link_previews/ab/x.jpg", token: "t")
        let imageCalls = await api.imageCalls
        let downloaded = await downloads.value
        XCTAssertEqual(imageCalls, 1)
        XCTAssertEqual(downloaded, 1)
        let anonymous = await store.image(for: "k2", token: nil)
        XCTAssertNil(anonymous, "未登录不请求")

        let v3 = LinkPreviewStub(result: .failure(NetworkFailure(kind: .unknown, message: "")), imageError: NetworkFailure(kind: .notFound, message: "", statusCode: 404))
        let degraded = V4LinkPreviewImageStore(api: v3, download: { _ in Data([9]) })
        let firstDegraded = await degraded.image(for: "a", token: "t")
        let secondDegraded = await degraded.image(for: "b", token: "t")
        XCTAssertNil(firstDegraded)
        XCTAssertNil(secondDegraded)
        let v3Calls = await v3.imageCalls
        XCTAssertEqual(v3Calls, 1, "404 后不再请求")
    }

    func testImageStorePersistsToDiskAndCoalescesConcurrentRequests() async {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let disk = FileResourceCache(namespace: "lp-test", rootURL: root)
        let api = LinkPreviewStub(result: .failure(NetworkFailure(kind: .unknown, message: "")), imageURL: URL(string: "https://cos/disk.jpg")!)
        let downloads = Counter()
        let firstStore = V4LinkPreviewImageStore(api: api, diskCache: disk, download: { _ in
            try? await Task.sleep(nanoseconds: 30_000_000)
            await downloads.increment()
            return Data([4, 5, 6])
        })
        async let a = firstStore.image(for: "link_previews/cd/disk.jpg", token: "t")
        async let b = firstStore.image(for: "link_previews/cd/disk.jpg", token: "t")
        let (ra, rb) = await (a, b)
        XCTAssertEqual(ra, Data([4, 5, 6]))
        XCTAssertEqual(rb, Data([4, 5, 6]))
        let dlCount1 = await downloads.value
        XCTAssertEqual(dlCount1, 1, "并发请求应合并为一次下载")

        // 模拟退出会话或重启后新建 store：应直接命中磁盘缓存，不再请求签名或下载
        let secondStore = V4LinkPreviewImageStore(api: api, diskCache: disk, download: { _ in
            await downloads.increment()
            return Data([9, 9, 9])
        })
        let fromDisk = await secondStore.image(for: "link_previews/cd/disk.jpg", token: "t")
        XCTAssertEqual(fromDisk, Data([4, 5, 6]))
        let dlCount2 = await downloads.value
        XCTAssertEqual(dlCount2, 1, "新建 store 应命中磁盘缓存")
    }

    // MARK: 已读名单

    func testReadsExcludeSenderFromCountStackAndDetails() async {
        let readers = [
            MessageReadInfo(userID: "me", username: "me", readAt: Date()),
            MessageReadInfo(userID: "ana", username: "ana", readAt: Date()),
            MessageReadInfo(userID: "beto", username: "beto", readAt: Date()),
        ]
        let members = ["me", "ana", "beto", "carla"].map { RoomMember(userID: $0, username: $0) }
        let controller = MessageReadsController(
            api: ReadsStub(readers: readers), loadMembers: { _, _ in members }, roomID: "r", messageID: "m", senderID: "me"
        )
        await controller.refresh(token: "t")
        XCTAssertEqual(controller.readUsers.map(\.userID), ["ana", "beto"])
        XCTAssertEqual(controller.unreadMembers.map(\.userID), ["carla"])
        XCTAssertEqual(V4ReadStackModel(readers: controller.readUsers).total, 2)
        XCTAssertEqual(V4ReadsModel.readRows(readers: controller.readUsers, members: members, remarks: [:]).count, 2)
        XCTAssertEqual(MessageReadsController.excludingSender(readers, senderID: "").count, 3)
        // 只有发送者自己“已读”→ 暂无人已读。
        let onlyMe = MessageReadsController(
            api: ReadsStub(readers: [readers[0]]), loadMembers: { _, _ in members }, roomID: "r", messageID: "m", senderID: "me"
        )
        await onlyMe.refresh(token: "t")
        XCTAssertEqual(V4ReadStackModel(readers: onlyMe.readUsers).label, RedCodeL10n.string("v4_chat_read_none"))
    }

    // MARK: 录音锁定

    func testDragOntoLockKeepsRecordingUntilSend() async {
        let fake = LockFakeRecorder()
        let recorder = VoiceHoldRecorder(recorder: fake, tickInterval: 3_600, permissionStatus: { .granted }, clock: { 100 })
        var delivered = 0
        recorder.onRecorded = { _ in delivered += 1 }
        recorder.lockFrame = CGRect(x: 150, y: 500, width: 76, height: 76)
        recorder.cancelFrame = CGRect(x: 30, y: 500, width: 76, height: 76)
        recorder.press()
        for _ in 0..<200 where recorder.phase != .recording { try? await Task.sleep(nanoseconds: 5_000_000) }
        XCTAssertEqual(recorder.phase, .recording)
        recorder.dragChanged(translationY: -100, location: CGPoint(x: 300, y: 600))
        XCTAssertEqual(recorder.dragTarget, .cancel, "上滑超过阈值 = 取消")
        recorder.dragChanged(translationY: -200, location: CGPoint(x: 180, y: 530))
        XCTAssertTrue(recorder.isLocked)
        XCTAssertNil(recorder.dragTarget)
        recorder.release()
        XCTAssertEqual(recorder.phase, .recording, "锁定后松手继续录音")
        XCTAssertEqual(delivered, 0)
        recorder.dragChanged(translationY: -100, location: CGPoint(x: 60, y: 530))
        XCTAssertNil(recorder.dragTarget, "锁定后忽略拖动")
        recorder.sendLocked()
        XCTAssertEqual(delivered, 1)
        XCTAssertFalse(recorder.isLocked)
        XCTAssertEqual(recorder.phase, .idle)

        // 锁定后点删除：取消不发送。
        recorder.press()
        for _ in 0..<200 where recorder.phase != .recording { try? await Task.sleep(nanoseconds: 5_000_000) }
        recorder.lock()
        XCTAssertTrue(recorder.isLocked)
        recorder.tapCancel()
        XCTAssertFalse(recorder.isLocked)
        XCTAssertEqual(delivered, 1)
        XCTAssertEqual(fake.cancelCount, 1)
    }

    func testLockIgnoredBeforeRecorderStarts() {
        let recorder = VoiceHoldRecorder(recorder: LockFakeRecorder(), tickInterval: 3_600, permissionStatus: { .granted }, clock: { 0 })
        recorder.lock()
        XCTAssertFalse(recorder.isLocked)
        recorder.sendLocked()
        XCTAssertEqual(recorder.phase, .idle)
        XCTAssertEqual(
            VoiceDragResolver.target(
                translationY: -10, locationX: 10, locationY: 10, cancelFrame: nil, transcribeFrame: nil,
                transcribeEnabled: false, lockFrame: CGRect(x: 0, y: 0, width: 20, height: 20)
            ),
            .lock
        )
    }
}

// MARK: - 测试替身

private enum SendResult: Sendable {
    case ok
    case http(Int)
}

private actor StickerSendAPI: ChatAPIService {
    struct RichCall: Sendable {
        let content: String?
        let parts: [OutgoingMessagePart]
    }

    private(set) var richCalls: [RichCall] = []
    private(set) var textCalls: [String] = []
    private var outcomes: [SendResult]

    init(outcomes: [SendResult]) { self.outcomes = outcomes }

    private func next(_ content: String) throws -> ChatMessage {
        let outcome = outcomes.isEmpty ? .ok : outcomes.removeFirst()
        switch outcome {
        case .ok:
            return ChatMessage(id: "srv-\(UUID().uuidString)", roomID: "r1", senderID: "u1", senderName: "Yo", content: content, timestamp: Date())
        case .http(let status):
            throw NetworkFailure.http(statusCode: status, message: "HTTP \(status)", serverCode: nil)
        }
    }

    func fetchChats(token: String) async throws -> [ChatSummary] { [] }
    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }
    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        textCalls.append(content)
        return try next(content)
    }
    func sendRichMessage(roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?, token: String) async throws -> ChatMessage {
        richCalls.append(RichCall(content: content, parts: parts))
        return try next(content ?? "")
    }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

private actor LinkPreviewStub: LinkPreviewAPIService {
    private(set) var calls = 0
    private(set) var imageCalls = 0
    private let result: Result<LinkPreviewResolution, NetworkFailure>
    private let imageURL: URL?
    private let imageError: NetworkFailure?

    init(result: Result<LinkPreviewResolution, NetworkFailure>, imageURL: URL? = nil, imageError: NetworkFailure? = nil) {
        self.result = result
        self.imageURL = imageURL
        self.imageError = imageError
    }

    func resolveLinkPreview(url: String, token: String) async throws -> LinkPreviewResolution {
        calls += 1
        return try result.get()
    }

    func linkPreviewImageURL(key: String, token: String) async throws -> URL {
        imageCalls += 1
        if let imageError { throw imageError }
        return imageURL ?? URL(string: "https://cos/\(key)")!
    }
}

private actor Counter {
    private(set) var value = 0
    func increment() { value += 1 }
}

private actor ReadsStub: ChatActionsAPIService {
    let readers: [MessageReadInfo]
    init(readers: [MessageReadInfo]) { self.readers = readers }

    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] { readers }
    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {}
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] { [] }
    func searchSuggestions(prefix: String, token: String) async throws -> [String] { [] }
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] { [] }
}

@MainActor
private final class LockFakeRecorder: VoiceRecording {
    private(set) var cancelCount = 0

    func start() async throws {}

    func stop() throws -> PreparedUploadFile {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("lock-voice-\(UUID().uuidString).m4a")
        try Data("voice".utf8).write(to: url)
        return PreparedUploadFile(localURL: url, fileName: url.lastPathComponent, contentType: "audio/mp4", size: 5, kind: .audio, durationMilliseconds: 3_000)
    }

    func cancel() { cancelCount += 1 }
}
