import Foundation
import RedCodeCore

// 011 客户端 v4：贴纸消息（FR-020）与链接预览（FR-022/023）的数据与接口。
// 契约见 specs/011-client-v4/contracts/api-v4.md、docs/reference/api/link-previews.md；路由不带 `/api` 前缀。
// 旧服务端（v3）没有这些接口与字段：链接预览接口 404 时由调用方静默降级，贴纸 `extra` 被旧服务端忽略、按普通图片保存。

/// image 部件 `extra.sticker`：贴纸包与贴纸项（uuid 字符串）。
public struct ChatStickerRef: Codable, Equatable, Hashable, Sendable {
    public let packID: String
    public let itemID: String

    public init(packID: String, itemID: String) {
        self.packID = packID
        self.itemID = itemID
    }

    /// 两个 id 都非空才算有效；服务端规范化为小写，这里比较时也忽略大小写。
    public var isValid: Bool {
        !packID.trimmingCharacters(in: .whitespaces).isEmpty && !itemID.trimmingCharacters(in: .whitespaces).isEmpty
    }

    private enum CodingKeys: String, CodingKey {
        case packID = "pack_id"
        case itemID = "item_id"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        packID = (try? container.decode(String.self, forKey: .packID)) ?? ""
        itemID = (try? container.decode(String.self, forKey: .itemID)) ?? ""
    }
}

/// text 部件 `extra.link_preview`：服务端写入的预览快照（值为空的键省略）。
public struct ChatLinkPreviewSnapshot: Codable, Equatable, Sendable {
    public let url: String
    public let title: String?
    public let description: String?
    public let siteName: String?
    public let imageKey: String?
    public let imageWidth: Int?
    public let imageHeight: Int?

    public init(
        url: String,
        title: String? = nil,
        description: String? = nil,
        siteName: String? = nil,
        imageKey: String? = nil,
        imageWidth: Int? = nil,
        imageHeight: Int? = nil
    ) {
        self.url = url
        self.title = title
        self.description = description
        self.siteName = siteName
        self.imageKey = imageKey
        self.imageWidth = imageWidth
        self.imageHeight = imageHeight
    }

    /// 有网址且至少有标题 / 描述 / 站点名之一才画卡片。
    public var isDisplayable: Bool {
        !url.isEmpty && [title, description, siteName].contains { !($0?.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ?? true) }
    }

    /// 封面横向（宽 ≥ 高 × 1.3 且宽 ≥ 300）时铺满卡片宽度，否则右侧小方图（同 Telegram 网页预览）。
    public var prefersLargeImage: Bool {
        guard let width = imageWidth, let height = imageHeight, width > 0, height > 0 else { return false }
        return width >= 300 && Double(width) >= Double(height) * 1.3
    }

    private enum CodingKeys: String, CodingKey {
        case url
        case title
        case description
        case siteName = "site_name"
        case imageKey = "image_key"
        case imageWidth = "image_width"
        case imageHeight = "image_height"
    }

    /// 宽松解码：字段缺失或类型不对置空，空串视为缺失；没有 `url` 时整体解码失败（调用方按无预览处理）。
    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        func text(_ key: CodingKeys) -> String? {
            guard let value = try? container.decodeIfPresent(String.self, forKey: key) else { return nil }
            let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
            return trimmed.isEmpty ? nil : trimmed
        }
        func number(_ key: CodingKeys) -> Int? {
            if let value = try? container.decodeIfPresent(Int.self, forKey: key) { return value }
            if let value = try? container.decodeIfPresent(Double.self, forKey: key) { return Int(value) }
            return nil
        }
        guard let url = text(.url) else {
            throw DecodingError.keyNotFound(CodingKeys.url, .init(codingPath: decoder.codingPath, debugDescription: "link_preview 缺少 url"))
        }
        self.url = url
        title = text(.title)
        description = text(.description)
        siteName = text(.siteName)
        imageKey = text(.imageKey)
        imageWidth = number(.imageWidth)
        imageHeight = number(.imageHeight)
    }
}

/// `POST /link-previews/resolve` 的结果。
public struct LinkPreviewResolution: Decodable, Equatable, Sendable {
    public enum Status: String, Sendable {
        case ok
        case noPreview = "no_preview"
        case failed
        case blocked
        case unknown
    }

    public let status: Status
    public let url: String
    public let title: String?
    public let description: String?
    public let siteName: String?
    public let imageURL: String?
    public let imageWidth: Int?
    public let imageHeight: Int?
    public let previewToken: String?

    public init(
        status: Status,
        url: String,
        title: String? = nil,
        description: String? = nil,
        siteName: String? = nil,
        imageURL: String? = nil,
        imageWidth: Int? = nil,
        imageHeight: Int? = nil,
        previewToken: String? = nil
    ) {
        self.status = status
        self.url = url
        self.title = title
        self.description = description
        self.siteName = siteName
        self.imageURL = imageURL
        self.imageWidth = imageWidth
        self.imageHeight = imageHeight
        self.previewToken = previewToken
    }

    /// 只有 `ok` 且带 token 才显示草稿预览、发送时附带。
    public var isUsable: Bool {
        status == .ok && !(previewToken?.isEmpty ?? true)
            && [title, description, siteName].contains { !($0?.isEmpty ?? true) }
    }

    private enum CodingKeys: String, CodingKey {
        case status
        case url
        case title
        case description
        case siteName = "site_name"
        case imageURL = "image_url"
        case imageWidth = "image_width"
        case imageHeight = "image_height"
        case previewToken = "preview_token"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        func text(_ key: CodingKeys) -> String? {
            guard let value = try? container.decodeIfPresent(String.self, forKey: key) else { return nil }
            let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
            return trimmed.isEmpty ? nil : trimmed
        }
        let rawStatus = text(.status) ?? ""
        status = Status(rawValue: rawStatus) ?? .unknown
        url = text(.url) ?? ""
        title = text(.title)
        description = text(.description)
        siteName = text(.siteName)
        imageURL = text(.imageURL)
        imageWidth = try? container.decodeIfPresent(Int.self, forKey: .imageWidth)
        imageHeight = try? container.decodeIfPresent(Int.self, forKey: .imageHeight)
        previewToken = text(.previewToken)
    }
}

public enum LinkPreviewEndpoint: Sendable {
    public static let resolve = APIEndpoint(method: .post, path: "/link-previews/resolve")

    public static func image(key: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/link-previews/image", queryItems: [URLQueryItem(name: "key", value: key)])
    }
}

public protocol LinkPreviewAPIService: Sendable {
    func resolveLinkPreview(url: String, token: String) async throws -> LinkPreviewResolution
    /// 快照里的 `image_key` 换签名地址（接口 302 到对象存储，不跟随跳转、取 `Location`）。
    func linkPreviewImageURL(key: String, token: String) async throws -> URL
}

private struct LinkPreviewResolveRequest: Encodable, Sendable {
    let url: String
}

public struct LinkPreviewAPIClient: LinkPreviewAPIService {
    private let apiClient: APIClient
    private let environment: RedCodeEnvironment
    private let redirectTransport: any HTTPTransport
    private let clientVersion: ClientVersionInfo

    /// `redirectTransport` 必须不跟随跳转（默认 `NoRedirectHTTPTransport`），否则拿不到签名地址。
    public init(
        environment: RedCodeEnvironment,
        apiClient: APIClient? = nil,
        redirectTransport: any HTTPTransport = NoRedirectHTTPTransport(),
        clientVersion: ClientVersionInfo = .current
    ) {
        self.environment = environment
        self.apiClient = apiClient ?? APIClient(environment: environment)
        self.redirectTransport = redirectTransport
        self.clientVersion = clientVersion
    }

    public func resolveLinkPreview(url: String, token: String) async throws -> LinkPreviewResolution {
        try await apiClient.post(
            LinkPreviewEndpoint.resolve,
            body: LinkPreviewResolveRequest(url: url),
            bearerToken: token,
            as: LinkPreviewResolution.self
        )
    }

    public func linkPreviewImageURL(key: String, token: String) async throws -> URL {
        let endpoint = LinkPreviewEndpoint.image(key: key)
        var request = URLRequest(url: try endpoint.url(in: environment))
        request.httpMethod = "GET"
        request.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        request.setValue(APIClient.appLanguageHeaderValue, forHTTPHeaderField: APIClient.appLanguageHeaderName)
        clientVersion.apply(to: &request)
        for (name, value) in environment.additionalHTTPHeaders {
            request.setValue(value, forHTTPHeaderField: name)
        }
        let (data, response) = try await redirectTransport.data(for: request)
        return try Self.signedURL(from: response, data: data, requestURL: request.url)
    }

    /// 3xx 取 `Location`（相对地址按请求地址补全）；跟随了跳转的 2xx 取最终地址；其余按 HTTP 错误抛出。
    static func signedURL(from response: HTTPURLResponse, data: Data, requestURL: URL?) throws -> URL {
        if (300...399).contains(response.statusCode) {
            guard let location = response.value(forHTTPHeaderField: "Location"),
                  let url = URL(string: location, relativeTo: requestURL)?.absoluteURL else {
                throw NetworkFailure(kind: .invalidResponse, message: "链接预览图片缺少跳转地址")
            }
            return url
        }
        if (200...299).contains(response.statusCode), let url = response.url, url != requestURL {
            return url
        }
        throw NetworkFailure.http(
            statusCode: response.statusCode,
            message: "HTTP \(response.statusCode)",
            serverCode: APIClient.errorCode(from: data)
        )
    }
}

/// 不跟随 HTTP 跳转的传输层：把 3xx 原样交给调用方（用来读取签名地址）。
public final class NoRedirectHTTPTransport: HTTPTransport, @unchecked Sendable {
    private final class RedirectBlockerDelegate: NSObject, URLSessionTaskDelegate {
        func urlSession(
            _ session: URLSession,
            task: URLSessionTask,
            willPerformHTTPRedirection response: HTTPURLResponse,
            newRequest request: URLRequest,
            completionHandler: @escaping (URLRequest?) -> Void
        ) {
            completionHandler(nil)
        }
    }

    // 独立代理对象避免 URLSession 强持有 self 导致每次实例化都泄漏连接与对象。
    private let session = URLSession(configuration: .ephemeral, delegate: RedirectBlockerDelegate(), delegateQueue: nil)

    public init() {}

    deinit {
        session.finishTasksAndInvalidate()
    }

    public func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let (data, response) = try await session.data(for: request)
        guard let http = response as? HTTPURLResponse else {
            throw NetworkFailure(kind: .invalidResponse, message: "响应不是 HTTPURLResponse")
        }
        return (data, http)
    }
}
