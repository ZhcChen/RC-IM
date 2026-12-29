import SwiftUI
import RedCodeNetworking
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// v4 会话列表的界面部件（011 T027）：头像、会话行、分组胶囊、归档入口、编辑栏。
// 尺寸取自原型 `ui-v4/shared/components.css`（`.chat-row`）与 `ui-v4/mobile/app.css`（`.mobile-list`、`.folders`）。

// MARK: - 头像

/// 读取在线状态：没有注入在线状态控制器（预览、快照、测试）时恒为离线。
struct V4PresenceReader<Content: View>: View {
    let userID: String?
    @ViewBuilder let content: (Bool) -> Content
    @Environment(\.presenceController) private var controller

    var body: some View {
        if let controller, userID != nil {
            V4PresenceReaderContent(controller: controller, userID: userID, content: content)
        } else {
            content(false)
        }
    }
}

private struct V4PresenceReaderContent<Content: View>: View {
    @ObservedObject var controller: PresenceController
    let userID: String?
    let content: (Bool) -> Content

    var body: some View {
        content(controller.isOnline(userID))
    }
}

/// 会话 / 用户头像：有头像图片时显示图片（沿用现有签名地址解析与缓存），否则七色渐变 + 首字母；
/// 收藏夹为主色底星标。`presenceUserID` 非空时右下角显示在线点。
struct V4ChatAvatarView: View {
    let subject: ChatAvatarView.Subject
    let objectKey: String?
    let avatarURL: String?
    let name: String
    /// 渐变取色种子（用户 ID 或房间 ID，换名字不变色）。
    var colorSeed: String? = nil
    var size: CGFloat = 54
    var context: ChatAvatarContext = .empty
    var presenceUserID: String? = nil
    var isSaved = false

    @State private var resolvedURL: URL?
    @State private var decodedImage: LocalPreviewImage?

    var body: some View {
        V4PresenceReader(userID: presenceUserID) { online in
            V4Avatar(content, size: size, online: online)
        }
        .task(id: taskID) { await resolve() }
    }

    private var avatarCacheKey: String? {
        guard !isSaved,
              let version = AvatarImageLoader.versionKey(objectKey: objectKey, avatarURL: avatarURL) else { return nil }
        let bucket = size <= 44 ? 144 : 192
        return "avatar:\(subject)|\(version)|\(bucket)"
    }

    private var content: V4Avatar.Content {
        if isSaved { return .saved }
        if let decoded = decodedImage ?? avatarCacheKey.flatMap({ LocalMediaPreviewCache.shared.cached(forKey: $0) }) {
            return .image(Image(decorative: decoded.image, scale: 1))
        }
        if let resolvedURL, let image = platformImage(from: resolvedURL) { return .image(image) }
        return .initials(V4Avatar.initials(name), colorIndex: V4Avatar.colorIndex(for: colorSeed ?? name))
    }

    private var taskID: String {
        [String(describing: subject), objectKey ?? "", avatarURL ?? ""].joined(separator: "|")
    }

    private func resolve() async {
        guard !isSaved else { return }
        let isGroup: Bool
        let roomID: String
        let userID: String?
        switch subject {
        case .room(let id):
            isGroup = true
            roomID = id
            userID = nil
        case .user(let id):
            isGroup = false
            roomID = ""
            userID = id
        }
        guard let target = AvatarImageLoader.target(
            isGroup: isGroup, roomID: roomID, userID: userID, objectKey: objectKey, avatarURL: avatarURL
        ), let versionKey = AvatarImageLoader.versionKey(objectKey: objectKey, avatarURL: avatarURL) else {
            resolvedURL = nil
            return
        }
        if let cacheKey = avatarCacheKey, let hit = LocalMediaPreviewCache.shared.cached(forKey: cacheKey) {
            decodedImage = hit
            return
        }
        guard let token = context.token, let loader = context.loader else { return }
        // 私有读桶：只走签名地址，失败时保持首字母占位。
        let url = await loader.resolve(target: target, versionKey: versionKey, token: token)
        resolvedURL = url
        guard let url, let cacheKey = avatarCacheKey else { return }
        let bucket = size <= 44 ? 144 : 192
        decodedImage = await LocalMediaPreviewCache.shared.load(fileURL: url, cacheKey: cacheKey, isVideo: false, maxPixel: bucket)
    }
}

extension V4ChatAvatarView {
    /// 会话头像：私聊按对方用户、群聊按房间，收藏夹固定图标；私聊带在线点。
    init(chat: ChatSummary, title: String, size: CGFloat = 54, context: ChatAvatarContext, showsPresence: Bool = true) {
        self.init(
            subject: chat.roomType == .group ? .room(id: chat.roomID) : .user(id: chat.friendUserID),
            objectKey: chat.avatarObjectKey,
            avatarURL: chat.avatarURL,
            name: title,
            colorSeed: chat.friendUserID ?? chat.roomID,
            size: size,
            context: context,
            presenceUserID: showsPresence && chat.roomType == .privateChat ? chat.friendUserID : nil,
            isSaved: chat.roomType == .favorite
        )
    }
}

// MARK: - 会话行

/// 会话行（原型 `.mobile-list .chat-row`）：左右内边距 10 / 14、上下 6，头像 54，间距 10；
/// 名称 --fs-md 600 + 静音图标，时间 --fs-xs（自己发出的带送达勾）；预览 --fs-md 次要色；
/// 右侧 @ 角标 + 未读角标（静音灰底），无未读时显示置顶图标；行底 1pt 分隔线从文字列开始。
struct V4ChatRow<Avatar: View>: View {
    let model: V4ChatRowModel
    /// 编辑模式：nil 不显示复选圈。
    var picked: Bool? = nil
    var showsSeparator = true
    /// 021 FR-013：iPad 分栏时右栏正在显示的会话，行底高亮。
    var isCurrent = false
    @ViewBuilder let avatar: () -> Avatar

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            if let picked {
                V4Check(isOn: picked)
                    .padding(.leading, 6)
                    .padding(.trailing, 2)
                    .transition(.move(edge: .leading).combined(with: .opacity))
            }
            avatar()
            VStack(alignment: .leading, spacing: 3) {
                top
                bottom
            }
            .padding(.top, 4)
            .padding(.bottom, 8)
            .frame(maxWidth: .infinity, minHeight: 54, alignment: .leading)
            .overlay(alignment: .bottom) {
                if showsSeparator {
                    Rectangle().fill(theme.colors.separator).frame(height: 1)
                }
            }
        }
        .padding(.leading, 10)
        .padding(.trailing, 14)
        .padding(.vertical, 6)
        .background(picked == true || isCurrent ? theme.accent.accentSoft : theme.colors.bg)
        .contentShape(Rectangle())
        .accessibilityElement(children: .combine)
        .accessibilityLabel(Text(verbatim: accessibilitySummary))
        .accessibilityAddTraits(isCurrent ? .isSelected : [])
    }

    private var top: some View {
        HStack(spacing: 8) {
            HStack(spacing: 4) {
                Text(verbatim: model.title)
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                if model.showsMutedIcon {
                    V4Icon("mute", size: .xs).foregroundColor(theme.colors.textTertiary)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            HStack(spacing: 2) {
                if model.showsOutgoingTick {
                    V4Icon("check", size: .xs).foregroundColor(theme.colors.success)
                }
                Text(verbatim: model.time)
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .fixedSize()
        }
    }

    private var bottom: some View {
        HStack(spacing: 8) {
            if let draft = model.draftText {
                HStack(spacing: 4) {
                    Text(verbatim: RedCodeL10n.string("v4_chat_draft_prefix"))
                        .foregroundColor(theme.colors.danger)
                        .lineLimit(1)
                        .layoutPriority(1)
                    V4InlineEmoji.text(draft, fontSize: theme.fontScale.scaled(V4TextSize.md.points))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
                .font(theme.font(.md))
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityIdentifier("chat.row.draft")
            } else {
            HStack(spacing: 3) {
                if let sender = model.previewSender {
                    // 发送者名优先完整显示（原型 `.sender` 不收缩），正文再截断。
                    Text(verbatim: "\(sender):")
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                        .layoutPriority(1)
                }
                if let kind = model.previewKind {
                    V4Icon(kind.iconName, size: .xs).foregroundColor(theme.accent.accent)
                }
                V4InlineEmoji.text(model.previewText, fontSize: theme.fontScale.scaled(V4TextSize.md.points))
                    .foregroundColor(model.previewIsPlaceholder ? theme.colors.textTertiary : theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .font(theme.font(.md))
            .frame(maxWidth: .infinity, alignment: .leading)
            }
            trailing
        }
        .frame(minHeight: V4Tokens.Badge.size)
    }

    @ViewBuilder
    private var trailing: some View {
        HStack(spacing: 4) {
            // 024：“@”标记在未读数左侧；静音时它仍是强调色，未读数灰色（V4Badge 的 muted）。
            if model.showsMention {
                V4Icon("at", points: 15)
                    .foregroundColor(.white)
                    .frame(width: V4Tokens.Badge.size, height: V4Tokens.Badge.size)
                    .background(Circle().fill(theme.accent.accent))
                    .accessibilityIdentifier("chat.row.mention")
            }
            if let badge = model.badge {
                switch badge {
                case .count(let text):
                    V4Badge(text: text, muted: model.badgeMuted)
                case .marked:
                    Circle()
                        .fill(model.badgeMuted ? theme.colors.badgeMuted : theme.accent.accent)
                        .frame(width: V4Tokens.Badge.size, height: V4Tokens.Badge.size)
                }
            } else if model.showsPinMark {
                V4Icon("pin", size: .xs).foregroundColor(theme.colors.textTertiary)
            }
        }
        .fixedSize()
    }

    private var accessibilitySummary: String {
        var parts = [model.title]
        if let draft = model.draftText {
            parts.append("\(RedCodeL10n.string("v4_chat_draft_prefix")) \(draft)")
        } else if let sender = model.previewSender {
            parts.append("\(sender): \(model.previewText)")
        } else {
            parts.append(model.previewText)
        }
        if !model.time.isEmpty { parts.append(model.time) }
        switch model.badge {
        case .count(let text): parts.append("\(RedCodeL10n.string("v4_folder_unread")) \(text)")
        case .marked: parts.append(RedCodeL10n.string("v4_folder_unread"))
        case nil: break
        }
        if model.showsMention { parts.append(RedCodeL10n.string("chat_mention_badge_a11y")) }
        if model.isPinned { parts.append(RedCodeL10n.string("chat_conversation_pinned")) }
        if model.showsMutedIcon { parts.append(RedCodeL10n.string("chat_mute_notifications")) }
        return parts.joined(separator: ", ")
    }
}

// MARK: - 分组胶囊

struct V4FolderBarItem: Identifiable, Equatable {
    let id: String
    let title: String
    let badge: Int
}

/// 分组胶囊（原型 `.folders.glass`）：悬浮毛玻璃胶囊，高 40、内边距 3、圆角 20；每项高 34、左右 12、
/// --fs-md 500 次要色，选中主色 600；选中底色是一块主色浅底滑块，切换时带回弹滑到新位置；
/// 内容比屏幕窄时胶囊收紧居中，超出时横向滚动并把选中项滚到中间。
/// 不支持左右滑动切换（避免与会话行左滑冲突，同原型）。
struct V4FolderBar: View {
    let items: [V4FolderBarItem]
    @Binding var selection: String
    /// 撑满可用宽度（与上方搜索框同宽），各项均分；内容超出时仍横向滚动。
    var fillsWidth = false
    /// 跟手分页的分数位置（整数 = 停在该项，2.5 = 在第 2、3 项正中）；nil 时跟随 `selection`。
    var position: CGFloat?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering
    @State private var slots: [V4PageSlot] = []
    @State private var contentWidth: CGFloat = 0
    @State private var availableWidth: CGFloat = 0

    private static let space = "v4-folder-labels"

    private var resolvedPosition: CGFloat {
        position ?? CGFloat(items.firstIndex { $0.id == selection } ?? 0)
    }

    private var needsHorizontalScroll: Bool {
        availableWidth > 0 && contentWidth > availableWidth + 0.5
    }

    var body: some View {
        if staticRendering {
            // 离屏快照画不了 ScrollView：按滚动位置 0 画内容，超出可用宽度的部分裁掉。
            measureRow
                .hidden()
                .frame(minWidth: 0)
                .overlay(alignment: .leading) { labels(stretch: false).fixedSize() }
                .clipShape(Capsule())
                .background(V4GlassBackground(Capsule(), style: .bar))
        } else {
            adaptiveBar
        }
    }

    private var adaptiveBar: some View {
        // 仅用纯静态不可交互的 measureRow 在 background 中量取自然宽度，避免撑宽父容器或重复挂载交互树。
        // 默认 4 项不溢出时直接渲染等分 HStack，彻底规避 iOS 15 下 ScrollView+ScrollViewReader 吞点击与命中错位。
        Color.clear
            .frame(height: 40)
            .frame(maxWidth: fillsWidth ? .infinity : nil)
            .background(
                GeometryReader { geometry in
                    Color.clear
                        .onAppear { availableWidth = geometry.size.width }
                        .onChange(of: geometry.size.width) { availableWidth = $0 }
                }
            )
            .background(
                measureRow
                    .fixedSize(horizontal: true, vertical: false)
                    .hidden()
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
            )
            .overlay {
                if needsHorizontalScroll {
                    ScrollView(.horizontal, showsIndicators: false) {
                        ScrollViewReader { proxy in
                            labels(stretch: false)
                                .onAppear {
                                    DispatchQueue.main.async {
                                        proxy.scrollTo(selection, anchor: .center)
                                    }
                                }
                                .onChange(of: selection) { id in
                                    DispatchQueue.main.async {
                                        withAnimation(V4Motion.eased(0.25)) {
                                            proxy.scrollTo(id, anchor: .center)
                                        }
                                    }
                                }
                        }
                    }
                } else {
                    labels(stretch: fillsWidth)
                        .frame(maxWidth: fillsWidth ? .infinity : nil)
                }
            }
            .onChange(of: needsHorizontalScroll) { _ in
                slots = []
            }
            .onPreferenceChange(V4FolderContentWidthKey.self) { width in
                if abs(width - contentWidth) > 0.5 { contentWidth = width }
            }
            .clipShape(Capsule())
            .background(V4GlassBackground(Capsule(), style: .bar))
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("chat-folders")
    }

    private var measureRow: some View {
        HStack(spacing: 0) {
            ForEach(items) { item in
                HStack(spacing: 5) {
                    Text(verbatim: item.title)
                        .font(theme.font(.md, weight: .semibold))
                        .lineLimit(1)
                    if item.badge > 0 {
                        V4Badge(count: item.badge, muted: false, size: .small)
                    }
                }
                .fixedSize()
                .padding(.horizontal, 12)
                .frame(height: 40)
            }
        }
        .padding(.horizontal, 3)
        .fixedSize(horizontal: true, vertical: false)
        .background(
            GeometryReader { geometry in
                Color.clear.preference(key: V4FolderContentWidthKey.self, value: geometry.size.width)
            }
        )
    }

    private func labels(stretch: Bool) -> some View {
        let slider = V4FollowPaging.interpolatedFrame(slots, position: resolvedPosition)
        return ZStack(alignment: .topLeading) {
            if let slider {
                // 激活底色：x 与宽度随分数位置在相邻两项之间插值，手指停在一半就停在一半。
                Capsule()
                    .fill(theme.accent.accentSoft)
                    .frame(width: slider.width, height: 34)
                    .offset(x: slider.x, y: 3)
                    .allowsHitTesting(false)
            }
            HStack(spacing: 0) {
                ForEach(Array(items.enumerated()), id: \.element.id) { index, item in
                    itemButton(index: index, item: item, stretch: stretch, hasSlider: slider != nil)
                }
            }
            .padding(.horizontal, 3)
        }
        .frame(height: 40)
        .coordinateSpace(name: Self.space)
        .onPreferenceChange(V4FolderSlotKey.self) { value in
            let ordered = items.compactMap { value[$0.id] }
            if ordered.count == items.count, ordered != slots { slots = ordered }
        }
    }

    private func itemButton(index: Int, item: V4FolderBarItem, stretch: Bool, hasSlider: Bool) -> some View {
        let activation = V4FollowPaging.activation(index: index, position: resolvedPosition)
        let isActive = item.id == selection
        let strong = activation >= 0.5
        let textColor = V4ColorMix.mix(theme.colors.textSecondary, theme.accent.accent, activation)
        return Button {
            guard selection != item.id else { return }
            selection = item.id
        } label: {
            HStack(spacing: 5) {
                // 用隐藏的 semibold 占位保证动画中途切换字重不引发槽位宽度抖动。
                ZStack {
                    Text(verbatim: item.title)
                        .font(theme.font(.md, weight: .semibold))
                        .lineLimit(1)
                        .hidden()
                    Text(verbatim: item.title)
                        .font(theme.font(.md, weight: strong ? .semibold : .medium))
                        .foregroundColor(textColor)
                        .lineLimit(1)
                }
                if item.badge > 0 {
                    V4Badge(count: item.badge, muted: !strong, size: .small)
                }
            }
            .fixedSize()
            .padding(.horizontal, 12)
            .frame(maxWidth: stretch ? .infinity : nil)
            .frame(height: 40)
            .background {
                // 还没量到各项位置（首帧、离屏快照）时退回给激活项直接垫底色。
                if isActive, !hasSlider {
                    Capsule()
                        .fill(theme.accent.accentSoft)
                        .padding(.vertical, 3)
                        .allowsHitTesting(false)
                }
            }
            .background(
                GeometryReader { geometry in
                    // 容器坐标系含外层左右 3pt 内边距，滑块 y 偏移 3 与之对应。
                    let frame = geometry.frame(in: .named(Self.space))
                    Color.clear.preference(
                        key: V4FolderSlotKey.self,
                        value: [item.id: V4PageSlot(x: frame.minX, width: frame.width)]
                    )
                }
            )
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .id(item.id)
        .accessibilityAddTraits(isActive ? .isSelected : [])
        .accessibilityIdentifier("chat-folder-\(item.id)")
    }
}

private struct V4FolderSlotKey: PreferenceKey {
    static var defaultValue: [String: V4PageSlot] { [:] }
    static func reduce(value: inout [String: V4PageSlot], nextValue: () -> [String: V4PageSlot]) {
        value.merge(nextValue()) { $1 }
    }
}

private struct V4FolderContentWidthKey: PreferenceKey {
    static var defaultValue: CGFloat { 0 }
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) {
        value = max(value, nextValue())
    }
}

// MARK: - 归档入口与编辑栏

/// “已归档”入口行（原型 `.archive-row`）：--bg-secondary 底，灰底归档图标头像，名称次要色，预览为归档会话的名称。
struct V4ArchiveEntryRow: View {
    let names: [String]

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            V4Avatar(.icon("archive", background: theme.colors.badgeMuted), size: 54)
            VStack(alignment: .leading, spacing: 3) {
                Text(verbatim: RedCodeL10n.string("v4_archive_title"))
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                Text(verbatim: names.joined(separator: ", "))
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.leading, 10)
        .padding(.trailing, 14)
        .padding(.vertical, 6)
        .background(theme.colors.bgSecondary)
        .contentShape(Rectangle())
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier("chat-archive-entry")
    }
}

/// 搜索入口（原型 `.list-head .search`，只读）：外观同搜索框，点按进入搜索页。
struct V4SearchEntry: View {
    let placeholder: String
    let action: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            HStack(spacing: 6) {
                V4Icon("search", size: .sm)
                Text(verbatim: placeholder)
                    .font(theme.font(.md))
                    .lineLimit(1)
                Spacer(minLength: 0)
            }
            .foregroundColor(theme.colors.textSecondary)
            .padding(.horizontal, 10)
            .frame(height: 36)
            .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(theme.surfaces.field))
            .contentShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 16)
        .padding(.bottom, 6)
    }
}

extension Color {
    /// 与黑色按比例混合（CSS `color-mix(in srgb, <self> <amount>, #000)`）；取不到分量时原样返回。
    func v4Darkened(_ amount: Double) -> Color {
        #if canImport(UIKit)
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        guard UIColor(self).getRed(&r, green: &g, blue: &b, alpha: &a) else { return self }
        return Color(.sRGB, red: r * amount, green: g * amount, blue: b * amount, opacity: a)
        #elseif canImport(AppKit)
        guard let rgb = NSColor(self).usingColorSpace(.sRGB) else { return self }
        return Color(
            .sRGB,
            red: rgb.redComponent * amount,
            green: rgb.greenComponent * amount,
            blue: rgb.blueComponent * amount,
            opacity: rgb.alphaComponent
        )
        #else
        return self
        #endif
    }
}
