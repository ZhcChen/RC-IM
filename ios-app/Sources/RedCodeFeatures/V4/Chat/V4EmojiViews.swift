import SwiftUI
import Lottie

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// v4 自绘表情的显示（011 FR-013，T027 2b）：静态图 `V4Emoji/v4_emoji_<码点>`（App 资产目录，@1x/@2x/@3x），
// 大表情 Lottie `V4EmojiLottie/v4_emoji_<码点>`（数据资产，来自 `ui-v4/export/emoji/lottie/`）。
// 资产在 App 目标里；单测与离屏快照通过 `V4EmojiAssets.imageLoader` / `lottieLoader` 改为从仓库文件读取。

@MainActor
enum V4EmojiAssets {
    /// 按资产名取静态图；取不到时显示系统字体字符兜底。
    static var imageLoader: (String) -> Image? = { name in
        #if canImport(UIKit)
        return UIImage(named: name, in: .main, compatibleWith: nil).map(Image.init(uiImage:))
        #elseif canImport(AppKit)
        return Bundle.main.image(forResource: name).map(Image.init(nsImage:))
        #else
        return nil
        #endif
    }

    /// 按资产名取 Lottie JSON。
    static var lottieLoader: (String) -> Data? = { name in
        #if canImport(UIKit) || canImport(AppKit)
        return NSDataAsset(name: "V4EmojiLottie/\(name)", bundle: .main)?.data
        #else
        return nil
        #endif
    }

    private static var animations: [String: LottieAnimation] = [:]
    private static var missing: Set<String> = []

    static func image(for char: String, big: Bool = false) -> Image? {
        guard let name = V4EmojiCatalog.assetName(for: char, big: big) else { return nil }
        if let image = imageLoader(name) { return image }
        // 大图缺失时退回普通静态图。
        return big ? image(for: char, big: false) : nil
    }

    /// 解码后的动画（缓存）；资产缺失或解码失败返回 nil（调用方退回静态图）。
    static func animation(for char: String) -> LottieAnimation? {
        guard let name = V4EmojiCatalog.lottieAssetName(for: char), !missing.contains(name) else { return nil }
        if let cached = animations[name] { return cached }
        // 画布外扩：避免投影/高光预合成把动画底部切平（见 `LottieCanvasExpander`）。
        guard
            let raw = lottieLoader(name),
            let data = LottieCanvasExpander.expand(raw, margin: LottieCanvasExpander.margin),
            let animation = try? LottieAnimation.from(data: data)
        else {
            missing.insert(name)
            return nil
        }
        animations[name] = animation
        return animation
    }

    /// 测试换加载器后清缓存。
    static func resetCache() {
        animations.removeAll()
        missing.removeAll()
    }
}

/// 单个自绘表情（静态图）；不是自绘表情或资产缺失时用系统字体画字符。
struct V4EmojiImage: View {
    let char: String
    let size: CGFloat
    var big = false

    var body: some View {
        Group {
            if let image = V4EmojiAssets.image(for: char, big: big) {
                image.resizable().interpolation(.high).scaledToFit()
            } else {
                Text(verbatim: char)
                    .font(.system(size: size * 0.84))
                    .minimumScaleFactor(0.5)
            }
        }
        .frame(width: size, height: size)
        .accessibilityLabel(Text(verbatim: char))
    }
}

/// 表情回应 / 快捷回应的键：自绘表情画图，其它（服务端可能下发的任意回应）画字符。
struct V4ReactionGlyph: View {
    let key: String
    let size: CGFloat

    var body: some View {
        if V4EmojiCatalog.contains(key) {
            V4EmojiImage(char: key, size: size)
        } else {
            Text(verbatim: key).font(.system(size: size * 0.84))
        }
    }
}

/// 大表情（原型 `.big-emoji .big-glyphs`）：1 个 120、2 个 88、3 个 72pt，带投影。
/// 动效开关打开时播放 Lottie（`autoplay` 时出现即播两遍，点按重播），关闭或无动画资产时显示静止帧；离屏快照画静态大图。
struct V4BigEmojiGlyphs: View {
    let emojis: [String]
    let animate: Bool
    /// 出现时是否自动播放。历史消息传 false：进入会话、滚动列表时不重播，只在点按时播。
    var autoplay = true

    @Environment(\.v4StaticRendering) private var staticRendering
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap
    @State private var replay = 0

    var body: some View {
        let size = CGFloat(V4EmojiCatalog.bigEmojiSize(count: emojis.count))
        HStack(spacing: 2) {
            ForEach(Array(emojis.enumerated()), id: \.offset) { _, char in
                glyph(char, size: size)
            }
        }
        .shadow(color: Color.black.opacity(0.12), radius: 4, x: 0, y: 4)
        .contentShape(Rectangle())
        .onTapGesture { if animate, !shouldSuppressTap() { replay += 1 } }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(verbatim: emojis.joined()))
    }

    @ViewBuilder
    private func glyph(_ char: String, size: CGFloat) -> some View {
        if !staticRendering, let animation = V4EmojiAssets.animation(for: char) {
            LottieView(animation: animation)
                .playbackMode(
                    animate && (autoplay || replay > 0)
                        ? .playing(.fromProgress(0, toProgress: 1, loopMode: .repeat(2)))
                        : .paused(at: .progress(0))
                )
                .resizable()
                // 画布已外扩，按比例放大绘制区域后居中，表情显示大小不变。
                .frame(width: size * LottieCanvasExpander.scale, height: size * LottieCanvasExpander.scale)
                .frame(width: size, height: size)
                .allowsHitTesting(false)
                .id(replay)
        } else {
            V4EmojiImage(char: char, size: size, big: true)
        }
    }
}

/// 消息里的大表情：按本机“大表情动效”偏好决定是否播放。
struct V4BigEmojiMessageGlyphs: View {
    let emojis: [String]

    @ObservedObject private var preferences = V4ChatPreferences.shared
    /// 这一行第一次出现时就定下来：刚收到 / 刚发出的消息播一次，历史消息（进入会话、滚动回看）不自动播。
    @State private var autoplay: Bool

    /// 消息发出多久以内算“刚到”。
    static let freshWindow: TimeInterval = 8

    init(emojis: [String], sentAt: Date? = nil, now: Date = Date()) {
        self.emojis = emojis
        _autoplay = State(initialValue: Self.isFresh(sentAt: sentAt, now: now))
    }

    static func isFresh(sentAt: Date?, now: Date) -> Bool {
        guard let sentAt else { return false }
        return abs(now.timeIntervalSince(sentAt)) < freshWindow
    }

    var body: some View {
        V4BigEmojiGlyphs(emojis: emojis, animate: preferences.bigEmojiAnimation, autoplay: autoplay)
    }
}
