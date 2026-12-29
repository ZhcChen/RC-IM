import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

// MARK: - 存储占用分类（019 FR-031，设备级）

/// 存储分类：图片 / 视频 / 文件 / 语音 / 其他（头像、表情、未知类型）。
public enum StorageCategory: String, CaseIterable, Equatable, Sendable {
    case image
    case video
    case file
    case voice
    case other

    /// 按 MIME 归类附件缓存。
    public static func classify(mimeType: String) -> StorageCategory {
        let mime = mimeType.lowercased()
        if mime.hasPrefix("image/") { return .image }
        if mime.hasPrefix("video/") { return .video }
        if mime.hasPrefix("audio/") { return .voice }
        if mime.isEmpty || mime == "application/octet-stream" { return .other }
        return .file
    }

    public var titleKey: String { "v4_storage_category_\(rawValue)" }
}

/// 一次统计结果。
public struct StorageUsage: Equatable, Sendable {
    public var bytes: [StorageCategory: Int64]
    public var files: [StorageCategory: Int]

    public static let empty = StorageUsage(bytes: [:], files: [:])

    public init(bytes: [StorageCategory: Int64], files: [StorageCategory: Int]) {
        self.bytes = bytes
        self.files = files
    }

    public var totalBytes: Int64 { bytes.values.reduce(0, +) }

    public func bytes(_ category: StorageCategory) -> Int64 { bytes[category] ?? 0 }

    /// 各分类占总量的比例（0～1），用于占用条。
    public func fraction(_ category: StorageCategory) -> Double {
        let total = totalBytes
        guard total > 0 else { return 0 }
        return Double(bytes(category)) / Double(total)
    }

    /// 按附件缓存条目与头像 / 表情缓存大小统计。
    public static func compute(attachments: [CachedFileEntry], otherBytes: Int64) -> StorageUsage {
        var bytes: [StorageCategory: Int64] = [:]
        var files: [StorageCategory: Int] = [:]
        for entry in attachments {
            let category = StorageCategory.classify(mimeType: entry.mimeType)
            bytes[category, default: 0] += Int64(entry.size)
            files[category, default: 0] += 1
        }
        if otherBytes > 0 { bytes[.other, default: 0] += otherBytes }
        return StorageUsage(bytes: bytes, files: files)
    }
}

/// 自动下载的网络类型。
public enum AutoDownloadNetwork: String, CaseIterable, Equatable, Sendable {
    case wifi
    case cellular
}

/// 自动下载的会话类型。
public enum AutoDownloadChatKind: String, CaseIterable, Equatable, Sendable {
    case privateChat = "private"
    case group
}

/// 自动下载的媒体类型。
public enum AutoDownloadMedia: String, CaseIterable, Equatable, Sendable {
    case image
    case video
    case file
    case voice

    public static func from(partType: ChatMessageType) -> AutoDownloadMedia? {
        switch partType {
        case .image: .image
        case .video: .video
        case .file: .file
        case .audio: .voice
        default: nil
        }
    }
}

/// 自动下载矩阵：网络类型 × 会话类型 × 媒体类型 + 文件大小上限（设备级，存 UserDefaults）。
public struct AutoDownloadPolicy: Codable, Equatable, Sendable {
    /// 文件大小上限档位（字节）；nil 表示不限。
    public static let sizeLimitOptions: [Int64?] = [1_048_576, 5_242_880, 15_728_640, 52_428_800, 104_857_600, nil]

    public var enabled: Set<String>
    /// 超过此大小的文件 / 视频不自动下载；nil 不限。
    public var maxFileBytes: Int64?

    /// 默认：Wi‑Fi 下全部自动下载；移动网络只自动下载图片与语音；文件上限 15 MB。
    public static let `default`: AutoDownloadPolicy = {
        var keys = Set<String>()
        for chat in AutoDownloadChatKind.allCases {
            for media in AutoDownloadMedia.allCases { keys.insert(key(.wifi, chat, media)) }
            keys.insert(key(.cellular, chat, .image))
            keys.insert(key(.cellular, chat, .voice))
        }
        return AutoDownloadPolicy(enabled: keys, maxFileBytes: 15_728_640)
    }()

    public init(enabled: Set<String>, maxFileBytes: Int64?) {
        self.enabled = enabled
        self.maxFileBytes = maxFileBytes
    }

    static func key(_ network: AutoDownloadNetwork, _ chat: AutoDownloadChatKind, _ media: AutoDownloadMedia) -> String {
        "\(network.rawValue).\(chat.rawValue).\(media.rawValue)"
    }

    public func isEnabled(_ network: AutoDownloadNetwork, _ chat: AutoDownloadChatKind, _ media: AutoDownloadMedia) -> Bool {
        enabled.contains(Self.key(network, chat, media))
    }

    public func setting(_ network: AutoDownloadNetwork, _ chat: AutoDownloadChatKind, _ media: AutoDownloadMedia, _ on: Bool) -> AutoDownloadPolicy {
        var next = self
        let key = Self.key(network, chat, media)
        if on { next.enabled.insert(key) } else { next.enabled.remove(key) }
        return next
    }

    /// 某网络下某会话类型启用的媒体数（设置页行副标题）。
    public func enabledMedia(_ network: AutoDownloadNetwork, _ chat: AutoDownloadChatKind) -> [AutoDownloadMedia] {
        AutoDownloadMedia.allCases.filter { isEnabled(network, chat, $0) }
    }

    /// 是否自动下载：矩阵命中，且文件 / 视频不超过大小上限（图片、语音不受上限限制）。
    public func shouldAutoDownload(
        network: AutoDownloadNetwork,
        chat: AutoDownloadChatKind,
        media: AutoDownloadMedia,
        size: Int64?
    ) -> Bool {
        guard isEnabled(network, chat, media) else { return false }
        if let maxFileBytes, media == .file || media == .video, let size, size > maxFileBytes { return false }
        return true
    }
}

/// 自动下载矩阵的本机存储。
public final class AutoDownloadPolicyStore: @unchecked Sendable {
    public static let key = "redcode.storage.auto_download_policy"
    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func load() -> AutoDownloadPolicy {
        guard let data = defaults.data(forKey: Self.key),
              let policy = try? JSONDecoder().decode(AutoDownloadPolicy.self, from: data) else { return .default }
        return policy
    }

    public func save(_ policy: AutoDownloadPolicy) {
        if let data = try? JSONEncoder().encode(policy) { defaults.set(data, forKey: Self.key) }
    }
}

/// 数据与存储页：分类统计、分类清理、自动下载矩阵。
@MainActor
public final class StorageUsageController: ObservableObject {
    @Published public private(set) var usage: StorageUsage = .empty
    @Published public private(set) var isComputing = false
    @Published public private(set) var clearingCategory: StorageCategory?
    @Published public private(set) var policy: AutoDownloadPolicy
    @Published public private(set) var message: String?

    private let attachmentCache: AttachmentFileCache
    private let avatarCache: AvatarFileCache?
    private let emojiCache: EmojiFileCache?
    private let store: AutoDownloadPolicyStore
    /// 旧版“自动下载媒体”总开关：矩阵全关时同步关闭，否则打开（聊天页图片仍按它判断）。
    private let mediaPreferences: ChatMediaPreferences?
    /// 气泡读取的进程内矩阵副本；nil 不同步（测试）。
    private let policyState: AutoDownloadPolicyState?

    public init(
        attachmentCache: AttachmentFileCache,
        avatarCache: AvatarFileCache? = nil,
        emojiCache: EmojiFileCache? = nil,
        store: AutoDownloadPolicyStore = AutoDownloadPolicyStore(),
        mediaPreferences: ChatMediaPreferences? = .shared,
        policyState: AutoDownloadPolicyState? = .shared
    ) {
        self.attachmentCache = attachmentCache
        self.avatarCache = avatarCache
        self.emojiCache = emojiCache
        self.store = store
        self.mediaPreferences = mediaPreferences
        self.policyState = policyState
        self.policy = store.load()
    }

    public func refresh() async {
        isComputing = true
        defer { isComputing = false }
        let entries = await attachmentCache.entries()
        let avatars = await avatarCache?.totalSize() ?? 0
        let emoji = await emojiCache?.totalSize() ?? 0
        usage = StorageUsage.compute(attachments: entries, otherBytes: avatars + emoji)
    }

    /// 清理一个分类（“其他”同时清头像与表情缓存）。
    public func clear(_ category: StorageCategory) async {
        guard clearingCategory == nil else { return }
        clearingCategory = category
        defer { clearingCategory = nil }
        do {
            let keys = await attachmentCache.entries()
                .filter { StorageCategory.classify(mimeType: $0.mimeType) == category }
                .map(\.cacheKey)
            try await attachmentCache.remove(cacheKeys: keys)
            if category == .other {
                try await avatarCache?.clearAll()
                try await emojiCache?.clearAll()
            }
            message = RedCodeL10n.string("chat_cache_cleared")
        } catch {
            message = RedCodeUserText.message(for: error)
        }
        await refresh()
    }

    public func clearAll() async {
        for category in StorageCategory.allCases { await clear(category) }
    }

    public func setAutoDownload(_ network: AutoDownloadNetwork, _ chat: AutoDownloadChatKind, _ media: AutoDownloadMedia, _ on: Bool) {
        update(policy.setting(network, chat, media, on))
    }

    public func setMaxFileBytes(_ bytes: Int64?) {
        var next = policy
        next.maxFileBytes = bytes
        update(next)
    }

    public func resetAutoDownload() {
        update(.default)
    }

    public func clearMessage() { message = nil }

    private func update(_ next: AutoDownloadPolicy) {
        policy = next
        store.save(next)
        policyState?.update(next)
        mediaPreferences?.setAutoDownloadMedia(!next.enabled.isEmpty)
    }
}

// MARK: - 反馈（019 FR-032）

/// 反馈附带的诊断日志：复用本地文件日志，按行再脱敏一次（令牌、消息正文、手机号、邮箱、签名地址），
/// 只取最近几天、总量不超过服务端上限（超出时保留最新部分）。
public enum FeedbackDiagnosticLog {
    public static let maxBytes = FeedbackAttachmentPurpose.diagnosticLog.maxBytes - 64 * 1_024
    public static let defaultDays = 3

    /// 正文类键值对：带引号的值到引号结束；不带引号的值到行尾（`content=hello world` 整段，不止第一个词）。
    private static let contentPair = try! NSRegularExpression(
        pattern: #"((?<![A-Za-z0-9_])"?(?:content|text|body|message_text|caption|preview|phone|mobile)"?\s*[:=]\s*)("[^"]*"|'[^']*'|[^\r\n]+)"#,
        options: [.caseInsensitive]
    )
    /// 纯数字长串（≥7 位，像手机号 / 账号）兜底替换，字节数等带单位的数字不受影响。
    private static let longDigits = try! NSRegularExpression(pattern: #"(?<![\w.\-:=])\d{7,15}(?![\w.\-])"#)

    /// 单行脱敏：`LogRedactor` 规则 + 正文类键值对 + 号码兜底。
    public static func sanitize(line: String) -> String {
        var text = LogRedactor.redact(line)
        text = replace(contentPair, in: text) { "\($0[1])<redacted>" }
        text = replace(longDigits, in: text) { _ in "<number>" }
        return text
    }

    /// 文本整体脱敏（逐行）。
    public static func sanitize(text: String) -> String {
        text.split(separator: "\n", omittingEmptySubsequences: false).map { sanitize(line: String($0)) }.joined(separator: "\n")
    }

    /// 从日志目录拼出脱敏后的纯文本（最近 `days` 天，按时间先后），超出上限时只保留最新部分。
    public static func build(exporter: LogExporter, info: LogExportInfo, days: Int = defaultDays) -> Data {
        let selection = exporter.select(days: days)
        var header = [
            "app_version: \(info.appVersion)",
            "build_number: \(info.buildNumber)",
            "os: \(info.operatingSystem) \(info.operatingSystemVersion)",
            "device_model: \(info.deviceModel)",
            "locale: \(info.locale)",
            "date_range: \(selection.firstDay) ~ \(selection.lastDay)",
            "privacy: sanitized (no tokens, message content, phone numbers)",
            "",
        ].joined(separator: "\n")
        header = sanitize(text: header)
        var body = ""
        for file in selection.files.sorted(by: { ($0.day, -$0.part) < ($1.day, -$1.part) }) {
            guard let text = try? String(contentsOf: file.url, encoding: .utf8) else { continue }
            body += sanitize(text: text)
            if !body.hasSuffix("\n") { body += "\n" }
        }
        var data = Data((header + body).utf8)
        if data.count > maxBytes {
            let tail = Data(body.utf8).suffix(maxBytes - header.utf8.count - 32)
            data = Data((header + "…(earlier lines omitted)\n").utf8) + tail
        }
        return data
    }

    private static func replace(_ regex: NSRegularExpression, in text: String, _ transform: ([String]) -> String) -> String {
        let ns = text as NSString
        var result = ""
        var cursor = 0
        for match in regex.matches(in: text, range: NSRange(location: 0, length: ns.length)) {
            result += ns.substring(with: NSRange(location: cursor, length: match.range.location - cursor))
            let groups = (0..<match.numberOfRanges).map { index -> String in
                let range = match.range(at: index)
                return range.location == NSNotFound ? "" : ns.substring(with: range)
            }
            result += transform(groups)
            cursor = match.range.location + match.range.length
        }
        result += ns.substring(from: cursor)
        return result
    }
}

/// 反馈表单：分类、正文、联系方式、截图（≤4）、附带诊断日志（默认勾选）与设备信息。
@MainActor
public final class FeedbackFormController: ObservableObject {
    public struct Screenshot: Equatable, Identifiable, Sendable {
        public let id: UUID
        public let data: Data
        public let contentType: String

        public init(id: UUID = UUID(), data: Data, contentType: String = "image/jpeg") {
            self.id = id
            self.data = data
            self.contentType = contentType
        }
    }

    public enum Phase: Equatable, Sendable {
        case editing
        case submitting
        case submitted
        case failed(String)
    }

    @Published public var category: FeedbackCategory = .experience
    @Published public var content = ""
    @Published public var contact = ""
    @Published public var includeDiagnosticLog = true
    @Published public private(set) var screenshots: [Screenshot] = []
    @Published public private(set) var phase: Phase = .editing

    private let api: any FeedbackAPIService
    private let token: @MainActor () -> String?
    private let clientInfo: @MainActor () -> FeedbackClientInfo
    private let diagnosticLog: (@MainActor () async -> Data?)?

    public init(
        api: any FeedbackAPIService,
        token: @escaping @MainActor () -> String?,
        clientInfo: @escaping @MainActor () -> FeedbackClientInfo,
        diagnosticLog: (@MainActor () async -> Data?)?
    ) {
        self.api = api
        self.token = token
        self.clientInfo = clientInfo
        self.diagnosticLog = diagnosticLog
    }

    public var canAddScreenshot: Bool { screenshots.count < FeedbackSubmission.maxScreenshots }
    public var canAttachLog: Bool { diagnosticLog != nil }
    public var trimmedContent: String { content.trimmingCharacters(in: .whitespacesAndNewlines) }
    public var canSubmit: Bool {
        !trimmedContent.isEmpty && trimmedContent.count <= FeedbackSubmission.maxContentLength && phase != .submitting
    }

    public func addScreenshot(_ data: Data, contentType: String = "image/jpeg") {
        guard canAddScreenshot, !data.isEmpty, data.count <= FeedbackAttachmentPurpose.screenshot.maxBytes else { return }
        screenshots.append(Screenshot(data: data, contentType: contentType))
    }

    public func removeScreenshot(id: UUID) {
        screenshots.removeAll { $0.id == id }
    }

    /// 提交：先传截图与日志，再提交表单。成功返回 true。
    @discardableResult
    public func submit() async -> Bool {
        guard canSubmit, let token = token(), !token.isEmpty else { return false }
        phase = .submitting
        do {
            var keys: [String] = []
            for shot in screenshots {
                keys.append(try await api.uploadFeedbackAttachment(
                    FeedbackAttachmentPayload(purpose: .screenshot, contentType: shot.contentType, data: shot.data),
                    token: token
                ))
            }
            var logKey: String?
            if includeDiagnosticLog, let diagnosticLog, let data = await diagnosticLog(), !data.isEmpty {
                logKey = try await api.uploadFeedbackAttachment(
                    FeedbackAttachmentPayload(purpose: .diagnosticLog, contentType: "text/plain", data: data),
                    token: token
                )
            }
            let submission = try FeedbackSubmission(
                content: content,
                contact: contact,
                category: category,
                attachmentKeys: keys,
                diagnosticLogKey: logKey,
                clientInfo: clientInfo()
            )
            _ = try await api.submitFeedback(submission, token: token)
            phase = .submitted
            return true
        } catch {
            phase = .failed(RedCodeUserText.message(for: error))
            return false
        }
    }

    public func resetPhase() {
        if case .failed = phase { phase = .editing }
    }

    /// 提交成功后（或离开页面时）清空表单，回到编辑态；“附带诊断日志”恢复默认开。
    public func reset() {
        category = .experience
        content = ""
        contact = ""
        includeDiagnosticLog = true
        screenshots = []
        phase = .editing
    }
}

public extension FeedbackClientInfo {
    /// 当前设备信息（不含任何账号、号码、令牌）。
    static func current(network: String? = nil) -> FeedbackClientInfo {
        let bundle = Bundle.main
        let version = bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String
        let build = bundle.object(forInfoDictionaryKey: "CFBundleVersion") as? String
        let os = ProcessInfo.processInfo.operatingSystemVersion
        #if os(iOS)
        let osName = "iOS"
        #else
        let osName = "macOS"
        #endif
        return FeedbackClientInfo(
            appVersion: version,
            build: build,
            platform: ClientVersionInfo.currentPlatform,
            os: "\(osName) \(os.majorVersion).\(os.minorVersion).\(os.patchVersion)",
            model: deviceModelIdentifier(),
            network: network
        )
    }

    private static func deviceModelIdentifier() -> String {
        var systemInfo = utsname()
        uname(&systemInfo)
        let mirror = Mirror(reflecting: systemInfo.machine)
        let identifier = mirror.children.reduce(into: "") { result, element in
            guard let value = element.value as? Int8, value != 0 else { return }
            result.append(Character(UnicodeScalar(UInt8(value))))
        }
        return identifier.isEmpty ? "unknown" : identifier
    }
}
