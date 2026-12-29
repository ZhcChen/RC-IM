import SwiftUI

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// 正文内联自绘表情（011 FR-013，T027 收尾）：文字气泡、引用摘要、会话列表预览里的基础表情
// 换成 `V4Emoji/v4_emoji_<码点>` 静态图，与文字基线对齐、随字号缩放；不在自绘集合内的 emoji
// （ZWJ 组合、带肤色、FE0E 文本样式、清单外字符）保持系统字体。只改显示，复制 / 发送仍为原 Unicode。

/// 正文切片：拼接后与原文逐字相同。
public enum V4InlineEmojiPiece: Equatable, Sendable {
    case text(String)
    /// `original` 是原文里的字形簇（可能不带 FE0F），`canonical` 是自绘清单里的写法（取资产用）。
    case emoji(original: String, canonical: String)

    public var source: String {
        switch self {
        case let .text(text): text
        case let .emoji(original, _): original
        }
    }
}

public enum V4InlineEmoji {
    /// 按字形簇切分：自绘表情单独成片，其余相邻字符合并成文字片。
    /// - ZWJ 序列（👨‍👩‍👧）、肤色（👍🏽）、FE0E 文本样式（❤︎）是一个字形簇但不在清单里 → 文字片（系统字体）。
    /// - “❤” 与 “❤️” 都算自绘表情（与 `V4EmojiCatalog.contains` 一致）。
    public static func split(_ text: String) -> [V4InlineEmojiPiece] {
        var pieces: [V4InlineEmojiPiece] = []
        var buffer = ""
        for character in text {
            let raw = String(character)
            if let canonical = canonical(for: raw) {
                if !buffer.isEmpty { pieces.append(.text(buffer)); buffer = "" }
                pieces.append(.emoji(original: raw, canonical: canonical))
            } else {
                buffer.append(character)
            }
        }
        if !buffer.isEmpty { pieces.append(.text(buffer)) }
        return pieces
    }

    /// 正文里有没有需要换图的表情（没有时调用方直接走原来的纯文字路径）。
    public static func containsCustomEmoji(_ text: String) -> Bool {
        text.contains { canonical(for: String($0)) != nil }
    }

    /// 单个字形簇对应的自绘写法；只接受“整个字形簇就是清单里的表情”，避免把肤色 / ZWJ 拆开。
    static func canonical(for cluster: String) -> String? {
        // 先排除明显不是 emoji 的普通字符，减少查表。
        guard cluster.unicodeScalars.contains(where: { $0.properties.isEmoji && $0.value > 0x7F }) else { return nil }
        // FE0E 明确要求文本样式，保持系统字体。
        if cluster.unicodeScalars.contains(where: { $0.value == 0xFE0E }) { return nil }
        return V4EmojiCatalog.canonical(cluster)
    }

    /// 内联图边长（相对字号）：约等于字体上行高（0.95em），底边落在文字基线上。
    /// 实测（`V4InlineEmojiTests.testInlineEmojiKeepsLineHeight`）：`Text(Image)` 的高度超过字体上行高、
    /// 或用负的 `baselineOffset` 下移，都会按超出量撑高整行（每行 +1～6pt）；0.95em、不偏移时四档字号行高都与纯文字一致。
    public static let sizeRatio: CGFloat = 0.95
    /// 基线偏移（相对字号）：0 = 底边对齐基线。
    public static let baselineRatio: CGFloat = 0

    public static func glyphSize(fontSize: CGFloat) -> CGFloat { (fontSize * sizeRatio).rounded() }
    public static func baselineOffset(fontSize: CGFloat) -> CGFloat { (fontSize * baselineRatio).rounded() }
}

// MARK: - 显示

@MainActor
enum V4InlineEmojiImages {
    #if canImport(UIKit)
    typealias PlatformImage = UIImage
    #elseif canImport(AppKit)
    typealias PlatformImage = NSImage
    #endif

    /// 按资产名取原图（App 资产目录）；单测与离屏快照换成从仓库文件读取。
    static var loader: (String) -> PlatformImage? = { name in
        #if canImport(UIKit)
        return UIImage(named: name, in: .main, compatibleWith: nil)
        #elseif canImport(AppKit)
        return Bundle.main.image(forResource: name)
        #endif
    }

    private static var cache: [String: Image] = [:]
    private static var missing: Set<String> = []

    /// 按目标边长（pt）缩放后的图：`Text(Image)` 用图片固有尺寸排版，不能 `.resizable()`，所以预先缩好。
    static func image(for canonical: String, points: CGFloat) -> Image? {
        guard let name = V4EmojiCatalog.assetName(for: canonical), !missing.contains(name) else { return nil }
        let key = "\(name)@\(points)"
        if let cached = cache[key] { return cached }
        guard let source = loader(name) else {
            missing.insert(name)
            return nil
        }
        let image = Image(platformImage: resized(source, points: points)).renderingMode(.original)
        cache[key] = image
        return image
    }

    static func resetCache() {
        cache.removeAll()
        missing.removeAll()
    }

    private static func resized(_ source: PlatformImage, points: CGFloat) -> PlatformImage {
        let size = CGSize(width: points, height: points)
        #if canImport(UIKit)
        let format = UIGraphicsImageRendererFormat.preferred()
        format.scale = max(format.scale, 3)
        format.opaque = false
        return UIGraphicsImageRenderer(size: size, format: format).image { _ in
            source.draw(in: CGRect(origin: .zero, size: size))
        }
        #elseif canImport(AppKit)
        // NSImage 保留全部分辨率的位图，只改逻辑尺寸，绘制时按目标像素挑最合适的那张。
        let copy = (source.copy() as? NSImage) ?? source
        copy.size = NSSize(width: points, height: points)
        return copy
        #endif
    }
}

private extension Image {
    init(platformImage: V4InlineEmojiImages.PlatformImage) {
        #if canImport(UIKit)
        self.init(uiImage: platformImage)
        #elseif canImport(AppKit)
        self.init(nsImage: platformImage)
        #endif
    }
}

@MainActor
extension V4InlineEmoji {
    /// 纯文字 → `Text`：自绘表情为内联图，其余为原文。资产缺失时退回原字符。
    static func text(_ string: String, fontSize: CGFloat) -> Text {
        guard containsCustomEmoji(string) else { return Text(verbatim: string) }
        return compose(split(string), fontSize: fontSize) { Text(verbatim: $0) }
    }

    /// 带样式的正文（链接、@所有人、搜索高亮）→ `Text`：按原文切片，文字片从 `attributed` 截取同一区间以保留样式。
    /// `attributed` 的字符必须与 `source` 逐字相同（`MessageBodySegmenter` 保证）。
    static func text(_ attributed: AttributedString, source: String, fontSize: CGFloat) -> Text {
        guard containsCustomEmoji(source) else { return Text(attributed) }
        return attributedText(split(source), attributed: attributed, fontSize: fontSize)
    }

    private static func compose(_ pieces: [V4InlineEmojiPiece], fontSize: CGFloat, plain: (String) -> Text) -> Text {
        let points = glyphSize(fontSize: fontSize)
        let offset = baselineOffset(fontSize: fontSize)
        var result = Text(verbatim: "")
        for piece in pieces {
            switch piece {
            case let .text(text):
                result = result + plain(text)
            case let .emoji(original, canonical):
                if let image = V4InlineEmojiImages.image(for: canonical, points: points) {
                    result = result + Text(image).baselineOffset(offset)
                } else {
                    result = result + plain(original)
                }
            }
        }
        return result
    }
}

@MainActor
extension V4InlineEmoji {
    static func attributedText(_ pieces: [V4InlineEmojiPiece], attributed: AttributedString, fontSize: CGFloat) -> Text {
        let points = glyphSize(fontSize: fontSize)
        let baseline = baselineOffset(fontSize: fontSize)
        let characters = attributed.characters
        var cursor = characters.startIndex
        var result = Text(verbatim: "")
        for piece in pieces {
            let length = piece.source.count
            let end = characters.index(cursor, offsetBy: length, limitedBy: characters.endIndex) ?? characters.endIndex
            let slice = AttributedString(attributed[cursor..<end])
            cursor = end
            switch piece {
            case .text:
                result = result + Text(slice)
            case let .emoji(_, canonical):
                if let image = V4InlineEmojiImages.image(for: canonical, points: points) {
                    result = result + Text(image).baselineOffset(baseline)
                } else {
                    result = result + Text(slice)
                }
            }
        }
        return result
    }
}
