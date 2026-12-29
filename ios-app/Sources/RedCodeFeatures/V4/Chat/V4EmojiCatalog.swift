import Foundation

// v4 自绘基础表情（011 FR-013、T020 导出资产）的纯逻辑：清单与分类、资产名、
// 纯表情消息（大表情）判定、最近使用。不依赖 SwiftUI，见 `V4EmojiTests`。
//
// 消息内容仍存 Unicode 字符（与 v3 互通），只在显示时换成自绘图：
// 面板、快捷回应与表态用静态图（`V4Emoji/v4_emoji_<码点>`），1～3 个纯表情的消息放大显示并播放 Lottie。

/// 表情分类（与 `ui-v4/export/emoji/manifest.json` 的 `category` 一致）。
public enum V4EmojiCategory: String, CaseIterable, Sendable {
    case smileys
    case people
    case symbols

    /// 分类标题的本地化键。
    var titleKey: String { "v4_emoji_category_\(rawValue)" }
    /// 分类条上的代表表情（自绘图）。
    var symbol: String {
        switch self {
        case .smileys: "😀"
        case .people: "👍"
        case .symbols: "❤️"
        }
    }
}

public struct V4EmojiEntry: Equatable, Hashable, Sendable {
    /// 存进消息的字符（含 FE0F 的写法与 v3 基础表情清单一致）。
    public let char: String
    public let category: V4EmojiCategory
    /// 是否进表情面板（😮 只用于快捷回应）。
    public let inPanel: Bool
}

public enum V4EmojiCatalog {
    /// 面板顺序 = v3 基础表情清单（`redCodeBuiltInEmoji`），另加只用于快捷回应的 😮。
    /// 分类取自导出清单；`V4EmojiTests` 逐项比对 `manifest.json`。
    public static let entries: [V4EmojiEntry] = {
        let people: Set<String> = ["👍", "👎", "👏", "🙌", "🙏", "🤝", "👋", "👌", "✌️", "🤞", "💪", "👊", "👉", "👀", "🤦", "🤷", "🙈"]
        let smileysEnd = 32 // 前 32 个是笑脸
        var list: [V4EmojiEntry] = redCodeBuiltInEmoji.enumerated().map { index, char in
            let category: V4EmojiCategory = index < smileysEnd ? .smileys : (people.contains(char) ? .people : .symbols)
            return V4EmojiEntry(char: char, category: category, inPanel: true)
        }
        list.append(V4EmojiEntry(char: "😮", category: .smileys, inPanel: false))
        return list
    }()

    /// 表情面板里的全部表情（按分类排列，分类内保持清单顺序）。
    public static func panel(_ category: V4EmojiCategory) -> [String] {
        entries.filter { $0.inPanel && $0.category == category }.map(\.char)
    }

    /// 快捷回应（与 v3 一致；原型 `QUICK`）。
    public static let quickReactions = ["👍", "❤️", "😂", "🎉", "😮", "😢"]

    /// 未使用过表情时“最近使用”的默认内容（原型 `recent` 初值）。
    public static let defaultRecent = ["😂", "❤️", "👍", "🙏", "😍", "🔥", "🎉", "😭"]

    private static let known: [String: V4EmojiEntry] = {
        var map: [String: V4EmojiEntry] = [:]
        for entry in entries {
            map[entry.char] = entry
            map[strippingVariation(entry.char)] = entry
        }
        return map
    }()

    /// 自绘表情里有这个字符（带不带 FE0F 都算）。
    public static func contains(_ char: String) -> Bool { known[char] != nil }

    /// 规范写法（统一成清单里的字符，如“❤” → “❤️”）；不认识返回 nil。
    public static func canonical(_ char: String) -> String? { known[char]?.char }

    /// 资产名：`v4_emoji_<码点>`，小写十六进制、多码点下划线连接、去掉 FE0F（与导出脚本一致）。
    public static func assetName(for char: String, big: Bool = false) -> String? {
        guard let canonical = canonical(char) else { return nil }
        let codepoints = canonical.unicodeScalars
            .filter { $0.value != 0xFE0F }
            .map { String($0.value, radix: 16) }
            .joined(separator: "_")
        return (big ? "v4_emoji_big_" : "v4_emoji_") + codepoints
    }

    /// Lottie 动画的数据资产名（与静态图同名，放在 `V4EmojiLottie` 目录）。
    public static func lottieAssetName(for char: String) -> String? { assetName(for: char) }

    static func strippingVariation(_ text: String) -> String {
        String(String.UnicodeScalarView(text.unicodeScalars.filter { $0.value != 0xFE0F }))
    }

    /// 纯表情消息（原型 `ChatlyEmoji.emojiOnly`）：去掉空白后只由 1～3 个自绘表情组成时返回这些表情（规范写法），
    /// 否则 nil（空串、含文字、4 个及以上、含不认识的 emoji）。
    public static func emojiOnly(_ text: String) -> [String]? {
        var out: [String] = []
        // 以字形簇为单位（“✌️” 是一个 Character，FE0F 可有可无）。
        for character in text where !character.isWhitespace {
            let raw = String(character)
            guard let entry = known[raw] ?? known[strippingVariation(raw)] else { return nil }
            out.append(entry.char)
            if out.count > 3 { return nil }
        }
        return out.isEmpty ? nil : out
    }

    /// 大表情尺寸（原型：1 个 120、2 个 88、3 个 72）。
    public static func bigEmojiSize(count: Int) -> Double {
        switch count {
        case 1: 120
        case 2: 88
        default: 72
        }
    }
}

/// 最近使用的表情与贴纸（本机，按账号无关；原型各保留 8 个）。
@MainActor
public final class V4EmojiRecents: ObservableObject {
    public enum Key {
        public static let emoji = "redcode.v4.emoji.recent"
        public static let stickers = "redcode.v4.sticker.recent"
    }

    public nonisolated static let limit = 8

    @Published public private(set) var emoji: [String]
    /// 最近发送的贴纸：`<pack_id>/<item_id>`。
    @Published public private(set) var stickers: [String]

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        let saved = (defaults.stringArray(forKey: Key.emoji) ?? []).compactMap(V4EmojiCatalog.canonical)
        emoji = saved.isEmpty ? V4EmojiCatalog.defaultRecent : Array(saved.prefix(Self.limit))
        stickers = Array((defaults.stringArray(forKey: Key.stickers) ?? []).prefix(Self.limit))
    }

    public func recordEmoji(_ char: String) {
        guard let canonical = V4EmojiCatalog.canonical(char) else { return }
        emoji = Self.pushing(canonical, into: emoji)
        defaults.set(emoji, forKey: Key.emoji)
    }

    public func recordSticker(packID: String, itemID: String) {
        stickers = Self.pushing(Self.stickerKey(packID: packID, itemID: itemID), into: stickers)
        defaults.set(stickers, forKey: Key.stickers)
    }

    public nonisolated static func stickerKey(packID: String, itemID: String) -> String { "\(packID)/\(itemID)" }

    nonisolated static func pushing(_ value: String, into list: [String]) -> [String] {
        Array(([value] + list.filter { $0 != value }).prefix(limit))
    }
}

/// 聊天相关的本机偏好（FR-029：只存本机）：大表情动效、链接预览显示（设置页“外观”）。
/// 另带一份服务端“发送链接预览”（`link_preview_enabled`）的内存镜像，由设置控制器同步，输入框据此决定是否解析预览。
@MainActor
public final class V4ChatPreferences: ObservableObject {
    public enum Key {
        public static let bigEmojiAnimation = "redcode.v4.chat.big_emoji_animation"
        public static let linkPreviewDisplay = "redcode.v4.chat.link_preview_display"
    }

    public static let shared = V4ChatPreferences()

    @Published public private(set) var bigEmojiAnimation: Bool
    @Published public private(set) var linkPreviewDisplay: Bool
    /// 服务端设置“发送时生成链接预览”（不持久化；v3 服务端或未读取时为 true，由服务端最终决定）。
    @Published public private(set) var sendsLinkPreviews = true

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        bigEmojiAnimation = defaults.object(forKey: Key.bigEmojiAnimation) as? Bool ?? true
        linkPreviewDisplay = defaults.object(forKey: Key.linkPreviewDisplay) as? Bool ?? true
    }

    public func setBigEmojiAnimation(_ on: Bool) {
        bigEmojiAnimation = on
        defaults.set(on, forKey: Key.bigEmojiAnimation)
    }

    public func setLinkPreviewDisplay(_ on: Bool) {
        linkPreviewDisplay = on
        defaults.set(on, forKey: Key.linkPreviewDisplay)
    }

    public func setSendsLinkPreviews(_ on: Bool) {
        sendsLinkPreviews = on
    }
}
