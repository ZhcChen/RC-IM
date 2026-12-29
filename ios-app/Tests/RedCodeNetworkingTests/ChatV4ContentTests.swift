import XCTest
import RedCodeCore
@testable import RedCodeNetworking

/// 011 T027 2b：贴纸 `extra.sticker` 与链接预览（token、快照、resolve、封面签名地址）的编解码。
final class ChatV4ContentTests: XCTestCase {
    private func encode(_ part: OutgoingMessagePart) throws -> [String: Any] {
        let data = try JSONEncoder().encode(part)
        return try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any])
    }

    // MARK: 贴纸

    func testImagePartEncodesStickerExtraAndOtherPartsDoNot() throws {
        var image = OutgoingMessagePart.attachment(type: .image, key: "messages/r1/a.png", mime: "image/png", width: 512, height: 512)
        image.sticker = ChatStickerRef(packID: "8F0C2D2E-0000-4000-8000-000000000001", itemID: "8f0c2d2e-0000-4000-8000-000000000002")
        let json = try encode(image)
        let sticker = try XCTUnwrap((json["extra"] as? [String: Any])?["sticker"] as? [String: String])
        XCTAssertEqual(sticker, ["pack_id": "8F0C2D2E-0000-4000-8000-000000000001", "item_id": "8f0c2d2e-0000-4000-8000-000000000002"])
        XCTAssertEqual(json["key"] as? String, "messages/r1/a.png", "基础字段不变（旧服务端照常按图片保存）")
        XCTAssertNil(try encode(image.withoutSticker)["extra"])

        var file = OutgoingMessagePart.attachment(type: .file, key: "messages/r1/a.pdf")
        file.sticker = ChatStickerRef(packID: "p", itemID: "i")
        XCTAssertNil(try encode(file)["extra"], "贴纸只在 image 部件")
        var invalid = OutgoingMessagePart.attachment(type: .image, key: "k")
        invalid.sticker = ChatStickerRef(packID: "p", itemID: " ")
        XCTAssertNil(try encode(invalid)["extra"])
    }

    func testStickerExtraDecodesAndRoundTripsThroughCache() throws {
        let json = #"""
        {"position": 0, "part_type": "image", "attachment": {"key": "messages/r1/a.png"},
         "extra": {"sticker": {"pack_id": "p1", "item_id": "i1"}, "poll_id": null}}
        """#
        let part = try JSONDecoder().decode(ChatMessagePart.self, from: Data(json.utf8))
        XCTAssertEqual(part.extra?.sticker, ChatStickerRef(packID: "p1", itemID: "i1"))
        let roundTrip = try JSONDecoder().decode(ChatMessagePart.self, from: JSONEncoder().encode(part))
        XCTAssertEqual(roundTrip, part, "本地缓存编码后不丢贴纸标识")

        let broken = try JSONDecoder().decode(
            ChatMessagePart.self,
            from: Data(#"{"position":0,"part_type":"image","extra":{"sticker":{"pack_id":"p1"}}}"#.utf8)
        )
        XCTAssertNil(broken.extra?.sticker, "缺 item_id 不算贴纸")
        let wrongType = try JSONDecoder().decode(
            ChatMessagePart.self,
            from: Data(#"{"position":0,"part_type":"image","extra":{"sticker":"x","poll_id":"p"}}"#.utf8)
        )
        XCTAssertNil(wrongType.extra?.sticker)
        XCTAssertEqual(wrongType.extra?.pollID, "p", "其它键不受影响")
    }

    func testMessageStickerRefFromPartsOrRawPayload() throws {
        let decoded = try JSONDecoder().decode(ChatMessage.self, from: Data(#"""
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"[Sticker]","message_type":"image",
         "parts":[{"position":0,"part_type":"image","attachment":{"key":"messages/r1/a.png"},
                   "extra":{"sticker":{"pack_id":"p1","item_id":"i1"}}}]}
        """#.utf8))
        XCTAssertEqual(decoded.stickerRef, ChatStickerRef(packID: "p1", itemID: "i1"))
        XCTAssertTrue(decoded.isSticker)
        let local = ChatMessage(
            id: "local-1", roomID: "r1", senderID: "u1", senderName: "Yo", content: "[Sticker]", messageType: .image,
            timestamp: Date(),
            parts: [ChatMessagePart(position: 0, partType: .image, attachment: ChatMessageAttachment(key: "file:///tmp/a.png"),
                                    extra: ChatMessagePart.Extra(pollID: nil, sticker: ChatStickerRef(packID: "p", itemID: "i")))]
        )
        XCTAssertTrue(local.isSticker, "本地待发送的贴纸也按贴纸画")
        let plain = ChatMessage(id: "x", roomID: "r1", senderID: "u1", senderName: "Yo", content: "[图片]", messageType: .image, timestamp: Date())
        XCTAssertFalse(plain.isSticker)
    }

    // MARK: 链接预览：发送与快照

    func testTextPartCarriesLinkPreviewTokenOnlyWhenPresent() throws {
        let json = try encode(.text("mira https://a.com", linkPreviewToken: "h.1.sig"))
        XCTAssertEqual(json["text"] as? String, "mira https://a.com")
        XCTAssertEqual(json["link_preview_token"] as? String, "h.1.sig")
        XCTAssertNil(try encode(.text("hola"))["link_preview_token"])
        XCTAssertNil(try encode(.text("hola", linkPreviewToken: ""))["link_preview_token"])
        let request = SendRichMessageRequest(parts: [.text("https://a.com", linkPreviewToken: "t")])
        let body = try XCTUnwrap(try JSONSerialization.jsonObject(with: JSONEncoder().encode(request)) as? [String: Any])
        XCTAssertNil(body["content"], "token 只能放在 text 部件，顶层不带 content")
    }

    func testLinkPreviewSnapshotDecodesWithMissingFields() throws {
        let full = try JSONDecoder().decode(ChatMessagePart.self, from: Data(#"""
        {"position":0,"part_type":"text","text":"https://example.com/a",
         "extra":{"link_preview":{"url":"https://example.com/a","title":"Título","description":"Desc","site_name":"Example",
                  "image_key":"link_previews/ab/abc.jpg","image_width":800,"image_height":420}}}
        """#.utf8))
        let snapshot = try XCTUnwrap(full.extra?.linkPreview)
        XCTAssertEqual(snapshot.siteName, "Example")
        XCTAssertEqual(snapshot.imageKey, "link_previews/ab/abc.jpg")
        XCTAssertTrue(snapshot.isDisplayable)
        XCTAssertTrue(snapshot.prefersLargeImage)

        let minimal = try JSONDecoder().decode(ChatLinkPreviewSnapshot.self, from: Data(#"{"url":"https://a.com","title":"  "}"#.utf8))
        XCTAssertNil(minimal.title, "空白当缺省")
        XCTAssertNil(minimal.imageKey)
        XCTAssertFalse(minimal.isDisplayable, "没有标题、描述、站点名不画卡片")
        XCTAssertFalse(minimal.prefersLargeImage)
        let square = ChatLinkPreviewSnapshot(url: "https://a.com", title: "A", imageWidth: 400, imageHeight: 400)
        XCTAssertFalse(square.prefersLargeImage, "方图画成小图")

        let noURL = try JSONDecoder().decode(
            ChatMessagePart.self,
            from: Data(#"{"position":0,"part_type":"text","text":"x","extra":{"link_preview":{"title":"A"}}}"#.utf8)
        )
        XCTAssertNil(noURL.extra?.linkPreview, "没有 url 视为无预览")
        let message = ChatMessage(id: "m", roomID: "r", senderID: "u", senderName: "U", content: "x", timestamp: Date(), parts: [full])
        XCTAssertEqual(message.linkPreview?.url, "https://example.com/a")
    }

    func testResolveResponseDecodesStatusAndUsability() throws {
        let ok = try JSONDecoder().decode(LinkPreviewResolution.self, from: Data(#"""
        {"status":"ok","url":"https://a.com/x","title":"A","description":null,"site_name":"A",
         "image_url":"https://cos/x.jpg?sig","image_width":800,"image_height":420,"preview_token":"h.1.s"}
        """#.utf8))
        XCTAssertEqual(ok.status, .ok)
        XCTAssertTrue(ok.isUsable)
        XCTAssertEqual(ok.previewToken, "h.1.s")
        for status in ["no_preview", "failed", "blocked", "weird"] {
            let other = try JSONDecoder().decode(
                LinkPreviewResolution.self,
                from: Data(#"{"status":"\#(status)","url":"https://a.com","title":null,"preview_token":null}"#.utf8)
            )
            XCTAssertFalse(other.isUsable, status)
        }
        let noToken = LinkPreviewResolution(status: .ok, url: "https://a.com", title: "A")
        XCTAssertFalse(noToken.isUsable, "没有 token 不显示（发送时也带不上）")
    }

    func testEndpointsHaveNoApiPrefix() throws {
        XCTAssertEqual(LinkPreviewEndpoint.resolve.path, "/link-previews/resolve")
        XCTAssertEqual(LinkPreviewEndpoint.resolve.method, .post)
        let image = LinkPreviewEndpoint.image(key: "link_previews/ab/abc.jpg")
        XCTAssertEqual(image.path, "/link-previews/image")
        XCTAssertEqual(image.queryItems, [URLQueryItem(name: "key", value: "link_previews/ab/abc.jpg")])
    }

    func testSignedURLComesFromRedirectLocation() throws {
        let request = URL(string: "https://api.example.com/link-previews/image?key=k")!
        let absolute = HTTPURLResponse(url: request, statusCode: 302, httpVersion: nil, headerFields: ["Location": "https://cos.example.com/x.jpg?sig=1"])!
        XCTAssertEqual(try LinkPreviewAPIClient.signedURL(from: absolute, data: Data(), requestURL: request).absoluteString, "https://cos.example.com/x.jpg?sig=1")
        let relative = HTTPURLResponse(url: request, statusCode: 307, httpVersion: nil, headerFields: ["Location": "/files/x.jpg"])!
        XCTAssertEqual(try LinkPreviewAPIClient.signedURL(from: relative, data: Data(), requestURL: request).absoluteString, "https://api.example.com/files/x.jpg")
        let missing = HTTPURLResponse(url: request, statusCode: 404, httpVersion: nil, headerFields: nil)!
        XCTAssertThrowsError(try LinkPreviewAPIClient.signedURL(from: missing, data: Data(), requestURL: request)) { error in
            XCTAssertTrue((error as? NetworkFailure)?.isMissingEndpoint == true, "v3 服务端 404 → 调用方降级")
        }
        let followed = HTTPURLResponse(url: URL(string: "https://cos.example.com/y.jpg")!, statusCode: 200, httpVersion: nil, headerFields: nil)!
        XCTAssertEqual(try LinkPreviewAPIClient.signedURL(from: followed, data: Data(), requestURL: request).absoluteString, "https://cos.example.com/y.jpg")
    }

    func testImageRequestSendsBearerAndReadsLocation() async throws {
        let transport = RedirectRecordingTransport()
        let client = LinkPreviewAPIClient(
            environment: try RedCodeEnvironment(kind: .test, apiBaseURL: URL(string: "https://api.example.com")!, webSocketURL: URL(string: "wss://api.example.com/ws")!),
            redirectTransport: transport
        )
        let url = try await client.linkPreviewImageURL(key: "link_previews/ab/abc.jpg", token: "tok")
        XCTAssertEqual(url.absoluteString, "https://cos.example.com/abc.jpg?sig=1")
        let sent = try XCTUnwrap(transport.lastRequest)
        XCTAssertEqual(sent.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        XCTAssertEqual(sent.url?.path, "/link-previews/image")
        XCTAssertEqual(URLComponents(url: sent.url!, resolvingAgainstBaseURL: false)?.queryItems?.first?.value, "link_previews/ab/abc.jpg")
    }
}

private final class RedirectRecordingTransport: HTTPTransport, @unchecked Sendable {
    var lastRequest: URLRequest?

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        lastRequest = request
        let response = HTTPURLResponse(
            url: request.url!, statusCode: 302, httpVersion: nil,
            headerFields: ["Location": "https://cos.example.com/abc.jpg?sig=1"]
        )!
        return (Data(), response)
    }
}
