import Foundation
import RedCodeNetworking
import RedCodeStorage

/// 私有读 COS 桶下的媒体加载：只通过后端换取签名 URL 下载，不直连裸地址。
enum SignedMediaFetcher {
    /// 判断下载失败是否可能由签名过期/失效引起，值得重新换一次签名。
    static func isSignatureFailure(_ error: Error) -> Bool {
        guard let failure = error as? NetworkFailure else { return false }
        switch failure.kind {
        case .forbidden, .unauthorized:
            return true
        default:
            return failure.statusCode == 403 || failure.statusCode == 401 || failure.statusCode == 410
        }
    }

    /// 换签名并下载；遇到 403/过期时重新换签名重试一次。签名接口返回 nil 视为不可用。
    static func fetch(
        sign: @Sendable () async throws -> URL?,
        download: @Sendable (URL) async throws -> (data: Data, mimeType: String?)
    ) async throws -> (data: Data, mimeType: String?)? {
        guard let first = try await sign() else { return nil }
        do {
            return try await download(first)
        } catch {
            guard isSignatureFailure(error) else { throw error }
        }
        guard let second = try await sign() else { return nil }
        return try await download(second)
    }
}

/// 会话/联系人等头像加载：有 key 用 key 做缓存版本；无 key 但有 avatarURL 时以其作为版本标记，
/// 并通过 `/users/{id}/avatar/url` 或 `/rooms/{id}/avatar/url` 换签名。永不请求裸地址。
/// 缓存沿用 `AvatarFileCache` 的 TTL（默认 7 天），过期后重新换签名。
struct AvatarImageLoader: Sendable {
    enum Target: Equatable, Sendable {
        case user(String)
        case room(String)
    }

    let mediaAPI: any MediaAPIService
    let cache: AvatarFileCache

    /// 返回应使用的签名目标；缺少 id 或没有任何头像标记时返回 nil（显示首字母占位）。
    static func target(
        isGroup: Bool,
        roomID: String,
        userID: String?,
        objectKey: String?,
        avatarURL: String?
    ) -> Target? {
        guard objectKey?.trimmedNonEmpty != nil || avatarURL?.trimmedNonEmpty != nil else { return nil }
        if isGroup {
            return roomID.trimmedNonEmpty.map { .room($0) }
        }
        return userID?.trimmedNonEmpty.map { .user($0) }
    }

    /// 缓存版本标记：优先 object key，其次 avatarURL（仅作为版本号，不会被请求）。
    static func versionKey(objectKey: String?, avatarURL: String?) -> String? {
        if let key = objectKey?.trimmedNonEmpty { return key }
        if let url = avatarURL?.trimmedNonEmpty { return "url:" + url }
        return nil
    }

    private static let inFlight = AvatarInFlightCoordinator()

    func resolve(target: Target, versionKey: String, token: String) async -> URL? {
        let mediaAPI = self.mediaAPI
        let cache = self.cache
        let coalesceKey = "\(target)|\(versionKey)"
        return await Self.inFlight.run(key: coalesceKey) {
            do {
                switch target {
                case .room(let roomID):
                    if let cached = try await cache.resolveRoomAvatar(roomID: roomID, objectKey: versionKey) {
                        return cached.fileURL
                    }
                    guard let result = try await SignedMediaFetcher.fetch(
                        sign: { try await mediaAPI.roomAvatarDownloadURL(roomID: roomID, token: token, expiresInSeconds: 3_600) },
                        download: { (try await mediaAPI.download(from: $0), nil) }
                    ) else { return nil }
                    return try await cache.saveRoomAvatar(
                        roomID: roomID,
                        objectKey: versionKey,
                        data: result.data,
                        suggestedExtension: Self.fileExtension(of: versionKey),
                        mimeType: result.mimeType
                    ).fileURL
                case .user(let userID):
                    if let cached = try await cache.resolveUserAvatar(userID: userID, objectKey: versionKey) {
                        return cached.fileURL
                    }
                    guard let result = try await SignedMediaFetcher.fetch(
                        sign: { try await mediaAPI.userAvatarDownloadURL(userID: userID, token: token, expiresInSeconds: 3_600) },
                        download: { (try await mediaAPI.download(from: $0), nil) }
                    ) else { return nil }
                    return try await cache.saveUserAvatar(
                        userID: userID,
                        objectKey: versionKey,
                        data: result.data,
                        suggestedExtension: Self.fileExtension(of: versionKey),
                        mimeType: result.mimeType
                    ).fileURL
                }
            } catch {
                return nil
            }
        }
    }

    private static func fileExtension(of key: String) -> String? {
        let path = key.hasPrefix("url:") ? (URL(string: String(key.dropFirst(4)))?.path ?? "") : key
        return URL(fileURLWithPath: path).pathExtension.trimmedNonEmpty
    }
}

private actor AvatarInFlightCoordinator {
    private var tasks: [String: Task<URL?, Never>] = [:]

    func run(key: String, operation: @escaping @Sendable () async -> URL?) async -> URL? {
        if let existing = tasks[key] {
            return await existing.value
        }
        let task = Task { await operation() }
        tasks[key] = task
        let result = await task.value
        tasks[key] = nil
        return result
    }
}

/// 从历史 `image_url` 推导表情对象 key（仅已知前缀，与后端 `get_emoji_download_url` 白名单一致）。
enum EmojiObjectKeyResolver {
    static let knownPrefixes = ["emoji-items/", "emoji-packs/"]

    static func objectKey(imageObjectKey: String?, imageURL: String) -> String? {
        if let key = imageObjectKey?.trimmedNonEmpty { return key }
        guard let raw = imageURL.trimmedNonEmpty else { return nil }

        var path = raw
        if let components = URLComponents(string: raw), components.scheme != nil {
            path = components.percentEncodedPath
        } else if let queryIndex = path.firstIndex(where: { $0 == "?" || $0 == "#" }) {
            path = String(path[..<queryIndex])
        }
        path = path.removingPercentEncoding ?? path

        // 仅接受前缀位于路径分段边界上的情况：`/emoji-items/...` 或开头即为前缀。
        for prefix in knownPrefixes {
            if path.hasPrefix(prefix) { return path }
            if let range = path.range(of: "/" + prefix) {
                return String(path[path.index(after: range.lowerBound)...])
            }
        }
        return nil
    }
}

private extension String {
    var trimmedNonEmpty: String? {
        let value = trimmingCharacters(in: .whitespacesAndNewlines)
        return value.isEmpty ? nil : value
    }
}
