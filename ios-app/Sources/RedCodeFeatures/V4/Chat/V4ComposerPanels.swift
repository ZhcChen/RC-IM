import SwiftUI
import RedCodeNetworking

// v4 输入区面板（011 T027 2b，原型 `ui-v4/mobile/chat.js` 的 `emojiPanel` / `attachSheet` / 录音 `recOverlay`）：
// 表情 / 贴纸面板、附件面板、按住录音覆盖层与锁定条。只换界面，发送、上传、录音沿用现有控制器。

// MARK: - 表情 / 贴纸面板

enum V4EmojiPanelTab: String, Hashable, CaseIterable {
    case emoji
    case sticker
}

/// 贴纸面板的分组（纯逻辑，见 `V4EmojiTests`）：最近使用（按记录顺序，已移除的贴纸包跳过）+ 我的贴纸包（空包不显示）。
struct V4StickerPanelModel: Equatable {
    struct Section: Equatable, Identifiable {
        let id: String
        let title: String
        let items: [EmojiItem]
    }

    let recent: [EmojiItem]
    let packs: [Section]

    init(packs myPacks: [EmojiPack], recentKeys: [String]) {
        let nonEmpty = myPacks.filter { !$0.items.isEmpty }
        var byKey: [String: EmojiItem] = [:]
        for pack in nonEmpty {
            for item in pack.items {
                byKey[V4EmojiRecents.stickerKey(packID: item.packID.isEmpty ? pack.id : item.packID, itemID: item.id)] = item
            }
        }
        recent = recentKeys.compactMap { byKey[$0] }
        packs = nonEmpty.map { Section(id: $0.id, title: DefaultStickerText.packName($0), items: $0.items) }
    }

    var isEmpty: Bool { packs.isEmpty }

    /// 发送时带的贴纸标识：贴纸项自带 `pack_id`，缺失时用所在包 id。
    static func stickerRef(for item: EmojiItem, in packs: [EmojiPack]) -> ChatStickerRef? {
        let packID = item.packID.isEmpty ? (packs.first { $0.items.contains { $0.id == item.id } }?.id ?? "") : item.packID
        let ref = ChatStickerRef(packID: packID, itemID: item.id)
        return ref.isValid ? ref : nil
    }
}

/// 贴纸图片的本机文件地址缓存（同步读，离屏快照与列表复用时首帧就有图）。
@MainActor
enum V4StickerImageCache {
    private static var urls: [String: URL] = [:]
    static func url(for item: EmojiItem) -> URL? { urls[item.id] }
    static func store(_ url: URL, for item: EmojiItem) { urls[item.id] = url }
}

/// 贴纸缩略图：透明底，加载中淡色圆角占位。
struct V4StickerThumb: View {
    let item: EmojiItem
    let size: CGFloat
    let resolve: ((EmojiItem) async -> URL?)?

    @Environment(\.v4Theme) private var theme
    @State private var fileURL: URL?

    var body: some View {
        let url = fileURL ?? V4StickerImageCache.url(for: item)
        ZStack {
            if let url, let image = platformImage(from: url) {
                image.resizable().scaledToFit()
            } else {
                RoundedRectangle(cornerRadius: 12, style: .continuous).fill(theme.colors.bgSecondary)
                V4Icon("sticker", size: .sm).foregroundColor(theme.colors.textTertiary)
            }
        }
        .frame(width: size, height: size)
        .task(id: item.id) {
            guard fileURL == nil, V4StickerImageCache.url(for: item) == nil, let resolve else { return }
            if let resolved = await resolve(item) {
                V4StickerImageCache.store(resolved, for: item)
                fileURL = resolved
            }
        }
    }
}

/// 表情 / 贴纸面板（原型 `.epanel`，高 300、实底、顶部分隔线）：顶部“表情 / 贴纸”胶囊页签，
/// 表情页：分类条（最近 / 笑脸 / 手势与人物 / 符号与物件）+ 8 列自绘表情 + 右下角删除键；
/// 贴纸页：贴纸包条（最近 / 各包 / 添加）+ 4 列贴纸。
struct V4EmojiPanel: View {
    @Binding var tab: V4EmojiPanelTab
    let recentEmoji: [String]
    let stickers: V4StickerPanelModel
    let isLoadingStickers: Bool
    let resolveSticker: ((EmojiItem) async -> URL?)?
    let onEmoji: (String) -> Void
    let onBackspace: () -> Void
    let onSticker: (EmojiItem) -> Void
    let onAddStickers: (() -> Void)?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    static let height: CGFloat = 300

    var body: some View {
        VStack(spacing: 0) {
            tabs
            if tab == .emoji { emojiPage } else { stickerPage }
        }
        .frame(height: Self.height)
        .frame(maxWidth: .infinity)
        .clipped()
        .background(theme.colors.bg)
        .overlay(alignment: .top) { theme.colors.separator.frame(height: 1 / 3) }
        .accessibilityIdentifier("composer-emoji-panel")
    }

    private var tabs: some View {
        HStack(spacing: 6) {
            ForEach(V4EmojiPanelTab.allCases, id: \.self) { item in
                Button {
                    withAnimation(V4Motion.eased(0.2)) { tab = item }
                } label: {
                    Text(RedCodeL10n.string(item == .emoji ? "v4_emoji_tab_emoji" : "v4_emoji_tab_stickers"))
                        .font(theme.font(.sm, weight: .semibold))
                        .foregroundColor(tab == item ? theme.accent.accent : theme.colors.textSecondary)
                        .padding(.horizontal, 14)
                        .padding(.vertical, 5)
                        .background(Capsule().fill(tab == item ? theme.accent.accentSoft : Color.clear))
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(tab == item ? .isSelected : [])
                .accessibilityIdentifier("composer-emoji-tab-\(item.rawValue)")
            }
        }
        .padding(.top, 8)
        .padding(.bottom, 4)
    }

    // MARK: 表情

    private enum EmojiSection: Hashable {
        case recent
        case category(V4EmojiCategory)
    }

    private var emojiSections: [(EmojiSection, String, [String])] {
        [(EmojiSection.recent, RedCodeL10n.string("v4_emoji_recent"), recentEmoji)]
            + V4EmojiCategory.allCases.map { (EmojiSection.category($0), RedCodeL10n.string($0.titleKey), V4EmojiCatalog.panel($0)) }
    }

    private var emojiPage: some View {
        ScrollViewReader { proxy in
            VStack(spacing: 0) {
                HStack(spacing: 4) {
                    barButton(id: "recent", label: RedCodeL10n.string("v4_emoji_recent")) {
                        V4Icon("clock", size: .sm).foregroundColor(theme.colors.icon)
                    } action: { withAnimation { proxy.scrollTo(EmojiSection.recent, anchor: .top) } }
                    ForEach(V4EmojiCategory.allCases, id: \.self) { category in
                        barButton(id: category.rawValue, label: RedCodeL10n.string(category.titleKey)) {
                            V4EmojiImage(char: category.symbol, size: 24)
                        } action: { withAnimation { proxy.scrollTo(EmojiSection.category(category), anchor: .top) } }
                    }
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 10)
                .padding(.bottom, 2)
                scrolling {
                    VStack(alignment: .leading, spacing: 0) {
                        ForEach(emojiSections, id: \.0) { section, title, emojis in
                            sectionTitle(title).id(section)
                            grid(emojis, columns: 8) { char in
                                Button { onEmoji(char) } label: {
                                    V4EmojiImage(char: char, size: 32)
                                        .frame(maxWidth: .infinity, minHeight: 42)
                                        .contentShape(Rectangle())
                                }
                                .buttonStyle(V4PressScaleStyle(scale: 1.15))
                                .accessibilityLabel(RedCodeL10n.format("insert_emoji", char))
                            }
                        }
                    }
                    .padding(.horizontal, 8)
                    .padding(.bottom, 60)
                }
            }
            .overlay(alignment: .bottomTrailing) {
                Button(action: onBackspace) {
                    V4Icon("backspace", size: .md)
                        .foregroundColor(theme.colors.text)
                        .frame(width: 52, height: 44)
                        .background(V4GlassBackground(Capsule(), style: .bar))
                        .contentShape(Capsule())
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.92))
                .padding(.trailing, 14)
                .padding(.bottom, 20)
                .accessibilityLabel(RedCodeL10n.string("v4_emoji_backspace"))
                .accessibilityIdentifier("composer-emoji-backspace")
            }
        }
    }

    // MARK: 贴纸

    private var stickerPage: some View {
        ScrollViewReader { proxy in
            VStack(spacing: 0) {
                horizontalScrolling {
                    HStack(spacing: 4) {
                        if !stickers.recent.isEmpty {
                            barButton(id: "sticker-recent", label: RedCodeL10n.string("v4_emoji_recent")) {
                                V4Icon("clock", size: .sm).foregroundColor(theme.colors.icon)
                            } action: { withAnimation { proxy.scrollTo("recent", anchor: .top) } }
                        }
                        ForEach(stickers.packs) { pack in
                            barButton(id: "sticker-pack-\(pack.id)", label: pack.title) {
                                if let first = pack.items.first {
                                    V4StickerThumb(item: first, size: 30, resolve: resolveSticker)
                                }
                            } action: { withAnimation { proxy.scrollTo(pack.id, anchor: .top) } }
                        }
                        if let onAddStickers {
                            barButton(id: "sticker-add", label: RedCodeL10n.string("add_sticker_pack")) {
                                V4Icon("plus", size: .sm).foregroundColor(theme.accent.accent)
                            } action: { onAddStickers() }
                        }
                    }
                    .padding(.horizontal, 10)
                    .padding(.top, 2)
                    .padding(.bottom, 6)
                }
                .overlay(alignment: .bottom) { theme.colors.separator.frame(height: 1 / 3) }
                if stickers.isEmpty {
                    stickerEmptyState
                } else {
                    scrolling {
                        VStack(alignment: .leading, spacing: 0) {
                            if !stickers.recent.isEmpty {
                                sectionTitle(RedCodeL10n.string("v4_emoji_recent")).id("recent")
                                stickerGrid(stickers.recent)
                            }
                            ForEach(stickers.packs) { pack in
                                sectionTitle(pack.title).id(pack.id)
                                stickerGrid(pack.items)
                            }
                        }
                        .padding(.horizontal, 8)
                        .padding(.bottom, 30)
                    }
                }
            }
        }
    }

    private var stickerEmptyState: some View {
        VStack(spacing: 10) {
            Spacer(minLength: 0)
            if isLoadingStickers {
                V4Spinner(size: 22)
                Text(RedCodeL10n.string("loading_stickers"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            } else {
                V4Icon("sticker", points: 34).foregroundColor(theme.colors.textTertiary)
                Text(RedCodeL10n.string("sticker_panel_empty_hint"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
                if let onAddStickers {
                    Button(action: onAddStickers) {
                        HStack(spacing: 6) {
                            V4Icon("plus", size: .sm)
                            Text(RedCodeL10n.string("add_sticker_pack")).font(theme.font(.md, weight: .semibold))
                        }
                        .foregroundColor(theme.accent.accent)
                        .padding(.horizontal, 16)
                        .frame(height: 36)
                    }
                    .buttonStyle(.plain)
                }
            }
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 24)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private func stickerGrid(_ items: [EmojiItem]) -> some View {
        grid(items, columns: 4) { item in
            Button { onSticker(item) } label: {
                V4StickerThumb(item: item, size: 72, resolve: resolveSticker)
                    .frame(maxWidth: .infinity, minHeight: 84)
                    .contentShape(Rectangle())
            }
            .buttonStyle(V4PressScaleStyle(scale: 1.08))
            .accessibilityLabel(RedCodeL10n.format("send_sticker", DefaultStickerText.itemLabel(item) ?? ""))
        }
    }

    // MARK: 通用

    private func sectionTitle(_ text: String) -> some View {
        Text(verbatim: text)
            .font(theme.font(.xs, weight: .semibold))
            .foregroundColor(theme.colors.textSecondary)
            .padding(EdgeInsets(top: 10, leading: 6, bottom: 4, trailing: 6))
            .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func barButton<Label: View>(
        id: String,
        label: String,
        @ViewBuilder content: () -> Label,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            content()
                .frame(width: 40, height: 40)
                .contentShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.92))
        .accessibilityLabel(label)
        .accessibilityIdentifier("composer-panel-\(id)")
    }

    /// 等宽网格（不用 Lazy 容器：表情只有 72 个，且离屏快照要一次画全）。
    private func grid<Item, Cell: View>(_ items: [Item], columns: Int, @ViewBuilder cell: @escaping (Item) -> Cell) -> some View {
        let rows = stride(from: 0, to: items.count, by: columns).map { Array(items[$0..<min($0 + columns, items.count)]) }
        return VStack(spacing: 0) {
            ForEach(rows.indices, id: \.self) { index in
                HStack(spacing: 0) {
                    ForEach(rows[index].indices, id: \.self) { column in
                        cell(rows[index][column])
                    }
                    ForEach(0..<(columns - rows[index].count), id: \.self) { _ in
                        Color.clear.frame(maxWidth: .infinity)
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func horizontalScrolling<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        if staticRendering {
            content().frame(maxWidth: .infinity, alignment: .leading)
        } else {
            ScrollView(.horizontal, showsIndicators: false) { content() }
        }
    }

    @ViewBuilder
    private func scrolling<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        if staticRendering {
            content().frame(minHeight: 0, maxHeight: .infinity, alignment: .top).clipped()
        } else {
            ScrollView(showsIndicators: false) { content() }
        }
    }
}

// MARK: - 附件面板

enum V4AttachTab: String, Hashable, CaseIterable {
    case photos
    case files
    case poll
}

/// 附件面板（原型 `attachSheet`）：底部面板（把手、标题、内容）+ 玻璃页签条“相册 / 文件 / 投票”（投票仅群聊且有权限）。
/// 相册与文件沿用系统选择器（照片选择器、文件导入），拍照 / 录像用系统相机，投票沿用现有建投票入口。
struct V4AttachSheet<PollContent: View>: View {
    @Binding var tab: V4AttachTab
    let showsPoll: Bool
    @Binding var sendOriginal: Bool
    let enabled: Bool
    let onPickPhotos: () -> Void
    let onPickFiles: () -> Void
    /// 拍照或录像（原型 `att-cam`，T048）；nil 时不显示该项（平台无相机能力）。
    var onCapture: (() -> Void)? = nil
    let onClose: () -> Void
    @ViewBuilder let poll: () -> PollContent

    @Environment(\.v4Theme) private var theme

    private var tabs: [V4AttachTab] { showsPoll ? V4AttachTab.allCases : [.photos, .files] }

    var body: some View {
        ZStack(alignment: .bottom) {
            theme.colors.overlay
                .ignoresSafeArea()
                .onTapGesture(perform: onClose)
                .accessibilityIdentifier("composer-attach-dim")
            VStack(spacing: 0) {
                Capsule().fill(theme.colors.badgeMuted).frame(width: 38, height: 5).padding(.top, 8).padding(.bottom, 2)
                HStack {
                    Text(RedCodeL10n.string(titleKey)).font(theme.font(.lg, weight: .semibold)).foregroundColor(theme.colors.text)
                    Spacer(minLength: 0)
                    if tab == .photos {
                        Button {
                            sendOriginal.toggle()
                        } label: {
                            HStack(spacing: 6) {
                                Circle()
                                    .strokeBorder(sendOriginal ? theme.accent.accent : theme.colors.badgeMuted, lineWidth: sendOriginal ? 5 : 1.6)
                                    .frame(width: 18, height: 18)
                                Text(RedCodeL10n.string("v4_attach_original")).font(theme.font(.sm))
                            }
                            .foregroundColor(sendOriginal ? theme.accent.accent : theme.colors.textSecondary)
                        }
                        .buttonStyle(.plain)
                        .accessibilityAddTraits(sendOriginal ? .isSelected : [])
                        .accessibilityIdentifier("composer-attach-original")
                    }
                }
                .padding(EdgeInsets(top: 6, leading: 16, bottom: 10, trailing: 16))
                content
                    .frame(maxWidth: .infinity, alignment: .top)
                    .padding(.bottom, 96)
            }
            .frame(maxWidth: .infinity)
            .background(
                UnevenTopRoundedRectangle(radius: 22).fill(theme.colors.bg)
                    .shadow(color: Color.black.opacity(0.15), radius: 15, x: 0, y: -8)
                    .ignoresSafeArea(edges: .bottom)
            )
            .overlay(alignment: .bottom) { tabBar.padding(.horizontal, 12).padding(.bottom, 26) }
        }
        .accessibilityIdentifier("composer-attach-sheet")
    }

    private var titleKey: String {
        switch tab {
        case .photos: "v4_attach_title_photos"
        case .files: "v4_attach_title_files"
        case .poll: "v4_attach_title_poll"
        }
    }

    @ViewBuilder
    private var content: some View {
        switch tab {
        case .photos:
            VStack(spacing: 0) {
                if let onCapture {
                    actionRow(icon: "camera", title: RedCodeL10n.string("v4_attach_camera"), identifier: "composer-attach-camera", action: onCapture)
                }
                actionRow(icon: "image", title: RedCodeL10n.string("v4_attach_pick_photos"), identifier: "composer-attach-photos", action: onPickPhotos)
                Text(RedCodeL10n.string("v4_attach_photos_hint"))
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(EdgeInsets(top: 8, leading: 16, bottom: 0, trailing: 16))
            }
        case .files:
            VStack(spacing: 0) {
                actionRow(icon: "folder", title: RedCodeL10n.string("v4_attach_pick_files"), identifier: "composer-attach-files", action: onPickFiles)
            }
        case .poll:
            poll().padding(.horizontal, 16)
        }
    }

    private func actionRow(icon: String, title: String, identifier: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 14) {
                V4Icon(icon, size: .md).foregroundColor(theme.accent.accent)
                Text(verbatim: title).font(theme.font(.md)).foregroundColor(theme.accent.accent)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 16)
            .frame(minHeight: 48)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.45)
        .accessibilityIdentifier(identifier)
    }

    private var tabBar: some View {
        HStack(spacing: 0) {
            ForEach(tabs, id: \.self) { item in
                Button {
                    withAnimation(V4Motion.eased(0.2)) { tab = item }
                } label: {
                    VStack(spacing: 1) {
                        V4Icon(item == .photos ? "image" : item == .files ? "file" : "poll", size: .md)
                        Text(RedCodeL10n.string(item == .photos ? "v4_attach_tab_photos" : item == .files ? "v4_attach_tab_files" : "v4_attach_tab_poll"))
                            .font(theme.font(10.5, weight: .semibold))
                            .lineLimit(1)
                    }
                    .foregroundColor(tab == item ? theme.accent.accent : theme.colors.text)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .background(Capsule().fill(tab == item ? theme.accent.accentSoft : Color.clear))
                    .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(tab == item ? .isSelected : [])
                .accessibilityIdentifier("composer-attach-tab-\(item.rawValue)")
            }
        }
        .padding(4)
        .frame(height: 60)
        .background(V4GlassBackground(Capsule(), style: .bar))
    }
}

// MARK: - 录音

/// 录音计时文案“m:ss,t”（原型 `rec-time`）。
enum V4VoiceTime {
    static func label(elapsed: TimeInterval) -> String {
        let safe = max(0, elapsed)
        let seconds = Int(safe)
        let tenths = Int((safe * 10).truncatingRemainder(dividingBy: 10))
        return "\(seconds / 60):" + String(format: "%02d", seconds % 60) + ",\(tenths)"
    }
}

/// 输入栏右侧的麦克风键：按住录音（沿用 `VoiceHoldRecorder` 状态机），上滑取消，拖到“锁定”松手免按，
/// 拖到“转文字”松手离线识别。录音中这个键由覆盖层里的大麦克风接替显示（键本身仍接收手势）。
struct V4VoiceMicButton: View {
    @ObservedObject var recorder: VoiceHoldRecorder
    let enabled: Bool

    @GestureState private var isPressing = false
    @State private var didPress = false
    @State private var pressToken = 0

    var body: some View {
        V4ComposerRoundButton(
            icon: "mic",
            label: RedCodeL10n.string("hold_to_record"),
            identifier: "composer-voice"
        ) {}
        .allowsHitTesting(false)
        .opacity(recorder.isActive ? 0 : 1)
        .frame(width: 44, height: 44)
        .contentShape(Circle())
        .gesture(
            DragGesture(minimumDistance: 0, coordinateSpace: .global)
                .updating($isPressing) { _, state, _ in state = true }
                .onChanged { value in
                    guard enabled, !recorder.isLocked else { return }
                    if !didPress {
                        didPress = true
                        recorder.press()
                    }
                    recorder.dragChanged(translationY: Double(value.translation.height), location: value.location)
                }
                .onEnded { _ in
                    didPress = false
                    recorder.release()
                }
        )
        .onChange(of: isPressing) { pressing in
            // 手势被系统打断时收不到 onEnded：用单调 token 替代在 asyncAfter 闭包内读取 @GestureState
            // （iOS 15/16 上 body 之外读 @GestureState 可能返回旧值 false 而误取消录音）。
            if pressing {
                pressToken += 1
                return
            }
            didPress = false
            let token = pressToken
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) {
                if token == pressToken, recorder.isActive, !recorder.isLocked { recorder.cancel() }
            }
        }
        // 按住录音后的拖动归录音（滑向取消 / 锁定），不触发全屏右滑返回。
        .v4ClaimsHorizontalSwipe()
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(RedCodeL10n.string(recorder.isActive ? "recording_release_to_send" : "hold_to_record")))
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier("composer-voice")
    }
}

/// 录音覆盖层（原型 `.rec`）：底部渐隐遮罩；三个目标圆（取消 / 锁定 / 转文字，手指靠近时放大、取消变红）；
/// 玻璃计时条（红点闪烁 + 时间 + 波形）；提示胶囊；右下角 92pt 主色麦克风（上滑取消时变红）。
/// 锁定后目标圆与大麦克风收起，计时条两侧换成删除与发送。
struct V4VoiceRecordingOverlay: View {
    @ObservedObject var recorder: VoiceHoldRecorder
    var transcribeAvailable: Bool = true
    /// 离屏快照：固定显示的录音时长（秒）。
    var frozenElapsed: TimeInterval? = nil

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        if recorder.phase == .recording || frozenElapsed != nil {
            ZStack(alignment: .bottom) {
                LinearGradient(
                    stops: [
                        .init(color: theme.colors.bg.opacity(0.96), location: 0),
                        .init(color: theme.colors.bg.opacity(0.86), location: 0.42),
                        .init(color: theme.colors.bg.opacity(0.4), location: 0.62),
                        .init(color: theme.colors.bg.opacity(0), location: 0.82),
                    ],
                    startPoint: .bottom,
                    endPoint: .top
                )
                .ignoresSafeArea()
                .allowsHitTesting(recorder.isLocked)
                if recorder.isLocked {
                    lockedBar
                } else {
                    holding
                }
            }
            .transition(.opacity)
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("voice-recording-overlay")
        }
    }

    private var target: VoiceDragTarget? { recorder.dragTarget }

    private var holding: some View {
        ZStack(alignment: .bottom) {
            HStack {
                targetCircle(.cancel, icon: "trash", label: RedCodeL10n.string("chat_cancel"), identifier: "voice-cancel")
                    .reportVoiceFrame { recorder.cancelFrame = $0 }
                Spacer(minLength: 0)
                targetCircle(.lock, icon: "lock", label: RedCodeL10n.string("v4_voice_lock"), identifier: "voice-lock")
                    .reportVoiceFrame { recorder.lockFrame = $0 }
                Spacer(minLength: 0)
                targetCircle(.transcribe, icon: nil, label: RedCodeL10n.string("media_transcribe_action"), identifier: "voice-transcribe")
                    .opacity(transcribeAvailable ? 1 : 0.45)
                    .reportVoiceFrame { recorder.transcribeFrame = $0 }
            }
            .padding(.horizontal, 30)
            .padding(.bottom, 190)

            Text(RedCodeL10n.string(hintKey))
                .font(theme.font(.sm))
                .foregroundColor(target == .cancel ? theme.colors.danger : theme.colors.textSecondary)
                .lineLimit(1)
                .minimumScaleFactor(0.8)
                .padding(.horizontal, 12)
                .padding(.vertical, 6)
                .background(Capsule().fill(theme.colors.bg).shadow(color: Color.black.opacity(0.08), radius: 5, x: 0, y: 2))
                .padding(.horizontal, 16)
                .padding(.bottom, 292)

            HStack(alignment: .bottom, spacing: 0) {
                timerCapsule
                    .padding(.leading, 14)
                    .padding(.bottom, 30)
                Spacer(minLength: 18)
                bigMic
                    .padding(.trailing, 6)
                    .padding(.bottom, 8)
            }
        }
        .allowsHitTesting(false)
    }

    private var hintKey: String {
        switch target {
        case .cancel: "voice_release_cancel_hint"
        case .transcribe: "media_transcribe_release_hint"
        case .lock, nil: "v4_voice_hint"
        }
    }

    private func targetCircle(_ kind: VoiceDragTarget, icon: String?, label: String, identifier: String) -> some View {
        let hot = target == kind
        return VStack(spacing: 2) {
            if let icon {
                V4Icon(icon, size: .md)
            } else {
                Text(RedCodeL10n.string("v4_voice_transcribe_glyph")).font(.system(size: 22, weight: .bold))
            }
            Text(verbatim: label).font(theme.font(11)).lineLimit(1).minimumScaleFactor(0.7)
        }
        .foregroundColor(hot ? .white : theme.colors.textSecondary)
        .frame(width: 76, height: 76)
        .background(
            Circle()
                .fill(hot ? (kind == .cancel ? theme.colors.danger : theme.accent.accent) : theme.colors.bg)
                .shadow(color: Color.black.opacity(0.12), radius: 8, x: 0, y: 4)
        )
        .scaleEffect(hot ? 1.18 : 1)
        .animation(V4Motion.eased(0.16), value: hot)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier)
    }

    private var timerCapsule: some View {
        HStack(spacing: 10) {
            Circle().fill(theme.colors.danger).frame(width: 10, height: 10)
            timeText
                .font(theme.font(.md, weight: .semibold).monospacedDigit())
                .foregroundColor(theme.colors.text)
                .frame(minWidth: 52, alignment: .leading)
            V4VoiceWave(seed: recorder.elapsedSeconds, animated: !staticRendering)
        }
        .padding(.horizontal, 14)
        .frame(height: 44)
        .frame(maxWidth: .infinity)
        .background(V4GlassBackground(Capsule(), style: .bar))
    }

    @ViewBuilder
    private var timeText: some View {
        if let frozenElapsed {
            Text(verbatim: V4VoiceTime.label(elapsed: frozenElapsed))
        } else {
            TimelineView(.periodic(from: .now, by: 0.1)) { _ in
                let elapsed = recorder.startedAt.map { ProcessInfo.processInfo.systemUptime - $0 } ?? 0
                Text(verbatim: V4VoiceTime.label(elapsed: elapsed))
            }
        }
    }

    private var bigMic: some View {
        let canceling = target == .cancel
        return ZStack {
            Circle().fill((canceling ? theme.colors.danger : theme.accent.accent).opacity(0.22)).frame(width: 120, height: 120)
            Circle()
                .fill(canceling ? theme.colors.danger : theme.accent.accent)
                .frame(width: 92, height: 92)
                .shadow(color: theme.accent.accent.opacity(0.45), radius: 12, x: 0, y: 8)
            V4Icon("mic", points: 34).foregroundColor(.white)
        }
        .frame(width: 92, height: 92)
    }

    /// 锁定后：删除 · 计时条 · 发送（松开手指后仍在录音，点发送才发出）。
    private var lockedBar: some View {
        VStack(spacing: 10) {
            Text(RedCodeL10n.string("v4_voice_locked_hint"))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .padding(.horizontal, 12)
                .padding(.vertical, 6)
                .background(Capsule().fill(theme.colors.bg).shadow(color: Color.black.opacity(0.08), radius: 5, x: 0, y: 2))
            HStack(spacing: 8) {
                Button { recorder.tapCancel() } label: {
                    V4Icon("trash", size: .md)
                        .foregroundColor(theme.colors.danger)
                        .frame(width: 44, height: 44)
                        .background(V4GlassBackground(Circle(), style: .bar))
                        .contentShape(Circle())
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.92))
                .accessibilityLabel(RedCodeL10n.string("cancel_send"))
                .accessibilityIdentifier("voice-locked-cancel")
                timerCapsule
                V4ComposerRoundButton(
                    icon: "send",
                    label: RedCodeL10n.string("chat_send_message"),
                    identifier: "voice-locked-send",
                    filled: true
                ) {
                    recorder.sendLocked()
                }
            }
            .padding(.horizontal, 10)
        }
        .padding(.bottom, 6)
    }
}

/// 录音波形（原型 `.rec-wave`）：22 根 3pt 主色短条，高度随时间起伏（只是动效，不是真实电平）。
struct V4VoiceWave: View {
    let seed: Int
    let animated: Bool

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if animated {
            TimelineView(.periodic(from: .now, by: 0.1)) { context in
                bars(time: context.date.timeIntervalSinceReferenceDate)
            }
        } else {
            bars(time: Double(seed) + 0.7)
        }
    }

    private func bars(time: TimeInterval) -> some View {
        let amp = 0.35 + abs(sin(time * 5.3)) * 0.45
        return HStack(spacing: 2) {
            ForEach(0..<22, id: \.self) { index in
                RoundedRectangle(cornerRadius: 1.5)
                    .fill(theme.accent.accent)
                    .frame(width: 3, height: 4 + abs(sin(time * 6 + Double(index) * 0.7)) * 14 * amp)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: 24, alignment: .leading)
        .clipped()
    }
}

private struct V4VoiceFrameKey: PreferenceKey {
    static let defaultValue: CGRect = .zero
    static func reduce(value: inout CGRect, nextValue: () -> CGRect) { value = nextValue() }
}

private extension View {
    /// 上报目标圆在 global 坐标系的位置，供录音拖拽命中判定。
    func reportVoiceFrame(_ report: @escaping (CGRect) -> Void) -> some View {
        background(
            GeometryReader { proxy in
                Color.clear.preference(key: V4VoiceFrameKey.self, value: proxy.frame(in: .global))
            }
        )
        .onPreferenceChange(V4VoiceFrameKey.self) { report($0) }
    }
}
