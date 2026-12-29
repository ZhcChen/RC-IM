import SwiftUI
import RedCodeNetworking

// 我的贴纸 / 贴纸商店 / 贴纸包详情（v4 外观，011 T031 收尾）。原型没有单独的贴纸管理页，按 v4 设置子页版式
// （分组卡片 + 行 + 胶囊按钮）重画；加载、搜索、添加 / 移除与错误文案沿用 `MyStickersController` 等控制器。

/// 贴纸页面所需的依赖集合：控制器工厂 + 图片解析。由设置页（`ChatSettingsView`）从 `EmojiStickerController` 构造。
public struct StickerFlow {
    public let makeMyStickers: @MainActor () -> MyStickersController
    public let makeStore: @MainActor () -> StickerStoreController
    public let makeDetail: @MainActor (String) -> StickerPackDetailController
    public let resolveImage: (EmojiItem) async -> URL?

    public init(
        makeMyStickers: @escaping @MainActor () -> MyStickersController,
        makeStore: @escaping @MainActor () -> StickerStoreController,
        makeDetail: @escaping @MainActor (String) -> StickerPackDetailController,
        resolveImage: @escaping (EmojiItem) async -> URL?
    ) {
        self.makeMyStickers = makeMyStickers
        self.makeStore = makeStore
        self.makeDetail = makeDetail
        self.resolveImage = resolveImage
    }

    @MainActor
    public init(stickers: EmojiStickerController, tokenProvider: @escaping @MainActor () -> String?) {
        self.init(
            makeMyStickers: { stickers.makeMyStickersController(tokenProvider: tokenProvider) },
            makeStore: { stickers.makeStoreController(tokenProvider: tokenProvider) },
            makeDetail: { stickers.makeDetailController(packID: $0, tokenProvider: tokenProvider) },
            resolveImage: { item in
                guard let token = await tokenProvider() else { return nil }
                return await stickers.resolveEmojiImage(item: item, token: token)
            }
        )
    }
}

// MARK: - 图片

/// 贴纸图片（私有读桶，经签名下载 + 本地缓存）；加载中 / 失败显示贴纸占位，失败可点击重试。
struct StickerImageView: View {
    let item: EmojiItem
    let resolve: (EmojiItem) async -> URL?
    var size: CGFloat = 56
    var cornerRadius: CGFloat = 10

    @State private var fileURL: URL?
    @State private var failed = false
    @State private var attempt = 0
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                .fill(theme.surfaces.field)
            if let fileURL, let image = platformImage(from: fileURL) {
                image.resizable().scaledToFit().padding(4)
            } else {
                V4Icon(failed ? "reload" : "sticker", points: size * 0.4)
                    .foregroundColor(theme.colors.textTertiary)
            }
        }
        .frame(width: size, height: size)
        .contentShape(Rectangle())
        .onTapGesture { if failed { failed = false; attempt += 1 } }
        .task(id: "\(item.id)#\(attempt)") {
            fileURL = nil
            failed = false
            let url = await resolve(item)
            fileURL = url
            failed = url == nil || platformImage(from: url!) == nil
        }
    }
}

struct StickerPackIcon: View {
    let pack: EmojiPack
    let resolve: (EmojiItem) async -> URL?
    var size: CGFloat = 46

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if pack.iconObjectKey != nil || (pack.iconURL?.isEmpty == false) {
            StickerImageView(
                item: EmojiItem(id: "pack-icon-\(pack.id)", packID: pack.id, imageURL: pack.iconURL ?? "", imageObjectKey: pack.iconObjectKey),
                resolve: resolve, size: size
            )
        } else if let first = pack.items.first {
            StickerImageView(item: first, resolve: resolve, size: size)
        } else {
            V4Icon(pack.packType == .suite ? "folder" : "smile", points: size * 0.45)
                .foregroundColor(theme.accent.accent)
                .frame(width: size, height: size)
                .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(theme.accent.accentSoft))
        }
    }
}

// MARK: - 行与网格

/// 贴纸包行：图标 46 + 名称 / 说明 + 右侧胶囊按钮（添加 = 主色实底，移除 = 红色浅底）；点行进入详情。
struct V4StickerPackRow: View {
    enum Action { case add, remove }

    let pack: EmojiPack
    let subtitle: String
    let action: Action
    let busy: Bool
    let resolve: (EmojiItem) async -> URL?
    var separator = false
    let onOpen: () -> Void
    let onAction: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            Button(action: onOpen) {
                HStack(spacing: 12) {
                    StickerPackIcon(pack: pack, resolve: resolve)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(verbatim: DefaultStickerText.packName(pack))
                            .font(theme.font(.md, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        if !subtitle.isEmpty {
                            Text(verbatim: subtitle)
                                .font(theme.font(.sm))
                                .foregroundColor(theme.colors.textSecondary)
                                .lineLimit(2)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            actionButton
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 72) }
        }
    }

    private var actionButton: some View {
        let isAdd = action == .add
        return Button(action: onAction) {
            Group {
                if busy {
                    V4Spinner(size: 14, color: isAdd ? .white : theme.colors.danger)
                } else {
                    Text(verbatim: RedCodeL10n.string(isAdd ? "sticker_add" : "sticker_remove")).lineLimit(1)
                }
            }
            .font(theme.font(.sm, weight: .semibold))
            .foregroundColor(isAdd ? .white : theme.colors.danger)
            .padding(.horizontal, 14)
            .frame(minWidth: 64, minHeight: 32)
            .background(Capsule().fill(isAdd ? theme.accent.accent : theme.colors.danger.opacity(0.1)))
            .contentShape(Capsule())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.96))
        .disabled(busy)
        .fixedSize()
    }
}

/// 4 列贴纸网格。
struct StickerGrid: View {
    let items: [EmojiItem]
    let resolve: (EmojiItem) async -> URL?
    var onSelect: ((EmojiItem) -> Void)?

    @Environment(\.v4Theme) private var theme
    private let columns = Array(repeating: GridItem(.flexible(), spacing: 8), count: 4)

    var body: some View {
        LazyVGrid(columns: columns, spacing: 10) {
            ForEach(items) { item in
                VStack(spacing: 4) {
                    StickerImageView(item: item, resolve: resolve, size: 64)
                        .frame(maxWidth: .infinity)
                    if let label = DefaultStickerText.itemLabel(item), !label.isEmpty {
                        Text(verbatim: label)
                            .font(theme.font(.xs))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                }
                .contentShape(Rectangle())
                .onTapGesture { onSelect?(item) }
            }
        }
    }
}

// MARK: - 我的表情

public struct MyStickersView: View {
    @StateObject private var controller: MyStickersController
    private let flow: StickerFlow
    @State private var route: V4StickerRoute?
    @Environment(\.dismiss) private var dismiss

    public init(flow: StickerFlow) {
        self.flow = flow
        _controller = StateObject(wrappedValue: flow.makeMyStickers())
    }

    public var body: some View {
        V4ContactsSubpage(
            title: RedCodeL10n.string("my_stickers"),
            onBack: { dismiss() },
            trailing: {
                V4BarButton(.text(RedCodeL10n.string("sticker_store"))) { route = .store }
                    .accessibilityIdentifier("my-stickers-store")
            }
        ) {
            V4MyStickersContent(
                packs: controller.packs,
                isLoading: controller.isLoading,
                operationMessage: controller.operationMessage,
                errorMessage: controller.errorMessage,
                removingIDs: controller.removingIDs,
                resolve: flow.resolveImage,
                onOpen: { route = .detail($0.id) },
                onRemove: { pack in Task { await controller.remove(pack) } },
                onBrowse: { route = .store }
            )
        }
        .redcodeNavigationDestination(item: $route) { route in
            V4StickerRouteView(route: route, flow: flow)
        }
        .task { await controller.refresh() }
    }
}

enum V4StickerRoute: Hashable, Identifiable {
    case store
    case detail(String)

    var id: String {
        switch self {
        case .store: "store"
        case .detail(let id): "detail-\(id)"
        }
    }
}

struct V4StickerRouteView: View {
    let route: V4StickerRoute
    let flow: StickerFlow

    var body: some View {
        switch route {
        case .store: StickerStoreView(flow: flow)
        case .detail(let id): StickerPackDetailView(flow: flow, packID: id)
        }
    }
}

struct V4MyStickersContent: View {
    let packs: [EmojiPack]
    let isLoading: Bool
    let operationMessage: String?
    let errorMessage: String?
    let removingIDs: Set<String>
    let resolve: (EmojiItem) async -> URL?
    let onOpen: (EmojiPack) -> Void
    let onRemove: (EmojiPack) -> Void
    let onBrowse: () -> Void

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if let operationMessage { V4InlineNotice(text: operationMessage, identifier: "my-stickers-notice") }
            if let errorMessage { V4InlineNotice(text: errorMessage, isError: true, identifier: "my-stickers-error") }
            if isLoading && packs.isEmpty {
                V4Loading(RedCodeL10n.string("loading_stickers"))
            } else if packs.isEmpty {
                if errorMessage == nil {
                    V4EmptyState(
                        icon: "sticker",
                        title: RedCodeL10n.string("no_sticker_packs"),
                        message: RedCodeL10n.string("add_sticker_pack_hint"),
                        actionTitle: RedCodeL10n.string("browse_stickers"),
                        action: onBrowse
                    )
                    .accessibilityIdentifier("my-stickers-empty")
                }
            } else {
                V4Section(footer: RedCodeL10n.string("my_stickers_description")) {
                    ForEach(Array(packs.enumerated()), id: \.element.id) { index, pack in
                        V4StickerPackRow(
                            pack: pack,
                            subtitle: pack.items.isEmpty
                                ? (pack.description ?? "")
                                : RedCodeL10n.format("sticker_added_count", Int32(pack.items.count)),
                            action: .remove,
                            busy: removingIDs.contains(pack.id),
                            resolve: resolve,
                            separator: index > 0,
                            onOpen: { onOpen(pack) },
                            onAction: { onRemove(pack) }
                        )
                        .accessibilityIdentifier("my-stickers-pack-\(pack.id)")
                    }
                }
            }
        }
    }
}

// MARK: - 表情商店

public struct StickerStoreView: View {
    @StateObject private var controller: StickerStoreController
    private let flow: StickerFlow
    @State private var openedPackID: String?
    @Environment(\.dismiss) private var dismiss

    public init(flow: StickerFlow) {
        self.flow = flow
        _controller = StateObject(wrappedValue: flow.makeStore())
    }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("sticker_store"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4StickerStoreContent(
                query: Binding(get: { controller.query }, set: { controller.onQueryChange($0) }),
                entries: controller.entries,
                isLoading: controller.isLoading,
                errorMessage: controller.errorMessage,
                mutatingIDs: controller.mutatingIDs,
                resolve: flow.resolveImage,
                onOpen: { openedPackID = $0.id },
                onToggle: { entry in Task { await controller.toggle(entry) } }
            )
        }
        .redcodeNavigationDestination(item: Binding(
            get: { openedPackID.map(V4StickerRoute.detail) },
            set: { if $0 == nil { openedPackID = nil } }
        )) { route in
            V4StickerRouteView(route: route, flow: flow)
        }
        .task { await controller.refresh() }
    }
}

struct V4StickerStoreContent: View {
    @Binding var query: String
    let entries: [StickerStoreEntry]
    let isLoading: Bool
    let errorMessage: String?
    let mutatingIDs: Set<String>
    let resolve: (EmojiItem) async -> URL?
    let onOpen: (StickerStoreEntry) -> Void
    let onToggle: (StickerStoreEntry) -> Void

    var body: some View {
        VStack(spacing: 0) {
            V4SearchField(RedCodeL10n.string("search_sticker_packs"), text: $query)
                .padding(.horizontal, 16)
                .padding(.top, 4)
                .padding(.bottom, 12)
            if let errorMessage { V4InlineNotice(text: errorMessage, isError: true, identifier: "sticker-store-error") }
            if isLoading && entries.isEmpty {
                V4Loading(RedCodeL10n.string("loading_stickers"))
            } else if entries.isEmpty {
                if errorMessage == nil {
                    let blank = query.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                    V4EmptyState(
                        icon: blank ? "sticker" : "search",
                        title: RedCodeL10n.string(blank ? "sticker_catalogue_empty" : "no_matching_sticker_packs"),
                        message: RedCodeL10n.string(blank ? "sticker_catalogue_empty_hint" : "try_another_keyword")
                    )
                }
            } else {
                V4Section {
                    ForEach(Array(entries.enumerated()), id: \.element.id) { index, entry in
                        V4StickerPackRow(
                            pack: entry.pack,
                            subtitle: entry.pack.description?.nilIfBlank
                                ?? (entry.pack.items.isEmpty ? "" : RedCodeL10n.format("sticker_count", Int32(entry.pack.items.count))),
                            action: entry.isAdded ? .remove : .add,
                            busy: mutatingIDs.contains(entry.id),
                            resolve: resolve,
                            separator: index > 0,
                            onOpen: { onOpen(entry) },
                            onAction: { onToggle(entry) }
                        )
                        .accessibilityIdentifier("sticker-store-pack-\(entry.id)")
                    }
                }
            }
        }
    }
}

// MARK: - 详情

public struct StickerPackDetailView: View {
    @StateObject private var controller: StickerPackDetailController
    private let flow: StickerFlow
    @Environment(\.dismiss) private var dismiss

    public init(flow: StickerFlow, packID: String) {
        self.flow = flow
        _controller = StateObject(wrappedValue: flow.makeDetail(packID))
    }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("sticker_pack"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4StickerPackDetailContent(
                detail: controller.detail,
                isLoading: controller.isLoading,
                isMutating: controller.isMutating,
                errorMessage: controller.errorMessage,
                resolve: flow.resolveImage,
                onToggle: { Task { await controller.toggle() } },
                onRetry: { Task { await controller.refresh() } }
            )
        }
        .task { await controller.refresh() }
    }
}

struct V4StickerPackDetailContent: View {
    let detail: StickerPackDetail?
    let isLoading: Bool
    let isMutating: Bool
    let errorMessage: String?
    let resolve: (EmojiItem) async -> URL?
    let onToggle: () -> Void
    let onRetry: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if isLoading && detail == nil {
            V4Loading(RedCodeL10n.string("loading_stickers"))
        } else if let detail {
            VStack(spacing: 0) {
                header(detail)
                if let errorMessage { V4InlineNotice(text: errorMessage, isError: true, identifier: "sticker-detail-error") }
                if detail.isAdded {
                    V4Section(RedCodeL10n.string("sticker_list")) {
                        StickerGrid(items: detail.items, resolve: resolve).padding(14)
                    }
                    V4ButtonStack {
                        V4WideButton(
                            title: RedCodeL10n.string(isMutating ? "media_processing" : "remove_sticker_pack"),
                            kind: .danger,
                            busy: isMutating,
                            identifier: "sticker-detail-remove",
                            action: onToggle
                        )
                        .disabled(isMutating)
                    }
                } else {
                    Text(verbatim: RedCodeL10n.string("add_sticker_pack_to_use"))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                        .multilineTextAlignment(.center)
                        .frame(maxWidth: .infinity)
                        .padding(.horizontal, 32)
                        .padding(.vertical, 12)
                    V4ButtonStack {
                        V4WideButton(
                            title: RedCodeL10n.string(isMutating ? "media_downloading" : "add_sticker_pack"),
                            icon: "plus",
                            busy: isMutating,
                            identifier: "sticker-detail-add",
                            action: onToggle
                        )
                        .disabled(isMutating)
                    }
                }
            }
        } else {
            V4ErrorState(
                title: errorMessage ?? RedCodeL10n.string("sticker_pack_not_found"),
                retry: onRetry
            )
        }
    }

    private func header(_ detail: StickerPackDetail) -> some View {
        VStack(spacing: 6) {
            StickerPackIcon(pack: detail.pack, resolve: resolve, size: 64)
                .padding(.bottom, 4)
            Text(verbatim: DefaultStickerText.packName(detail.pack))
                .font(theme.font(.xl, weight: .bold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
            if let description = detail.pack.description?.nilIfBlank {
                Text(verbatim: description)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if detail.pack.packType == .suite {
                Text(verbatim: RedCodeL10n.string("sticker_suite"))
                    .font(theme.font(.xs, weight: .semibold))
                    .foregroundColor(theme.accent.accent)
                    .padding(.horizontal, 10)
                    .frame(height: 22)
                    .background(Capsule().fill(theme.accent.accentSoft))
            }
        }
        .frame(maxWidth: .infinity)
        .padding(18)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
        .padding(.top, 8)
        .padding(.bottom, 14)
    }
}

private extension String {
    var nilIfBlank: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}
