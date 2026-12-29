import SwiftUI
import RedCodeCore
import RedCodeNetworking

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// 019 设置页补齐（原型 ui-v4/mobile/pages/settings.js）：数据与存储的分类占用与自动下载矩阵（FR-031）、
// 反馈分类 / 截图 / 诊断日志（FR-032）、隐私例外名单（FR-034）、自动翻译（FR-030）。
// 显示部件只接收数据与动作，容器把共享层控制器（`MessagingGaps/`）接进来；依赖缺失时由调用方降级为旧页面或隐藏入口。

// MARK: - 通用

/// 可选的 `ObservableObject`：有对象时观察它的变化，没有时按 nil 渲染（`@ObservedObject` 不能是可选）。
struct V4OptionalObserver<Object: ObservableObject, Content: View>: View {
    let object: Object?
    @ViewBuilder let content: (Object?) -> Content

    var body: some View {
        if let object {
            Observed(object: object, content: content)
        } else {
            content(nil)
        }
    }

    private struct Observed: View {
        @ObservedObject var object: Object
        let content: (Object?) -> Content
        var body: some View { content(object) }
    }
}

/// 截图缩略图（内存数据）。
enum V4ImageData {
    static func image(_ data: Data) -> Image? {
        #if canImport(UIKit)
        UIImage(data: data).map { Image(uiImage: $0) }
        #elseif canImport(AppKit)
        NSImage(data: data).map { Image(nsImage: $0) }
        #else
        nil
        #endif
    }

    /// 反馈截图统一压成 JPEG（最长边 2048，按质量逐级降低直到不超过服务端上限）。
    static func feedbackJPEG(_ data: Data, maxBytes: Int = FeedbackAttachmentPurpose.screenshot.maxBytes) -> Data? {
        #if canImport(UIKit)
        guard let source = UIImage(data: data) else { return nil }
        let longest = max(source.size.width, source.size.height)
        var image = source
        if longest > 2_048 {
            let scale = 2_048 / longest
            let size = CGSize(width: source.size.width * scale, height: source.size.height * scale)
            let format = UIGraphicsImageRendererFormat.default()
            format.scale = 1
            image = UIGraphicsImageRenderer(size: size, format: format).image { _ in source.draw(in: CGRect(origin: .zero, size: size)) }
        }
        for quality in [0.8, 0.6, 0.4] as [CGFloat] {
            if let jpeg = image.jpegData(compressionQuality: quality), jpeg.count <= maxBytes { return jpeg }
        }
        return nil
        #else
        return data.count <= maxBytes ? data : nil
        #endif
    }
}

// MARK: - 数据与存储：分类占用（FR-031）

/// 存储占用分组（原型 `storageCard`）：总量 + 分类占用条 + 图例（每类大小、占比，点按清理该类）。
struct V4StorageBreakdownSection: View {
    let usage: StorageUsage
    let isComputing: Bool
    let clearing: StorageCategory?
    let onClear: (StorageCategory) -> Void

    @Environment(\.v4Theme) private var theme

    /// 原型分类色：视频 6、图片 4、文件 2、语音 7、其他 1（`--name-N`）。
    static func colorIndex(_ category: StorageCategory) -> Int {
        switch category {
        case .image: 4
        case .video: 6
        case .file: 2
        case .voice: 7
        case .other: 1
        }
    }

    static func icon(_ category: StorageCategory) -> String {
        switch category {
        case .image: "image"
        case .video: "video"
        case .file: "file"
        case .voice: "mic"
        case .other: "data"
        }
    }

    var body: some View {
        V4Section(RedCodeL10n.string("v4_storage_breakdown"), footer: RedCodeL10n.string("v4_storage_clear_confirm_message")) {
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 8) {
                    Text(verbatim: formatCacheBytes(usage.totalBytes))
                        .font(theme.font(28, weight: .bold))
                        .foregroundColor(theme.colors.text)
                    if isComputing { V4Spinner(size: 16) }
                }
                Text(verbatim: RedCodeL10n.string("v4_storage_total"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 14, leading: 14, bottom: 10, trailing: 14))
            bar
                .padding(.horizontal, 14)
                .padding(.bottom, 8)
            ForEach(StorageCategory.allCases, id: \.self) { category in
                legendRow(category)
            }
        }
        .accessibilityIdentifier("data-storage-breakdown")
    }

    private var bar: some View {
        GeometryReader { proxy in
            HStack(spacing: 2) {
                if usage.totalBytes <= 0 {
                    Capsule().fill(theme.colors.badgeMuted)
                } else {
                    ForEach(StorageCategory.allCases.filter { usage.bytes($0) > 0 }, id: \.self) { category in
                        Rectangle()
                            .fill(theme.nameColor(Self.colorIndex(category)))
                            .frame(width: max(2, (proxy.size.width - 8) * usage.fraction(category)))
                    }
                    Spacer(minLength: 0)
                }
            }
            .clipShape(Capsule())
        }
        .frame(height: 10)
    }

    private func legendRow(_ category: StorageCategory) -> some View {
        let bytes = usage.bytes(category)
        let isClearing = clearing == category
        let fraction = usage.fraction(category)
        return Button { onClear(category) } label: {
            HStack(spacing: 10) {
                Circle().fill(theme.nameColor(Self.colorIndex(category))).frame(width: 10, height: 10)
                VStack(alignment: .leading, spacing: 0) {
                    Text(verbatim: RedCodeL10n.string(category.titleKey))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.text)
                    if let count = usage.files[category], count > 0 {
                        Text(verbatim: RedCodeL10n.format("v4_storage_files_count", count))
                            .font(theme.font(.xs))
                            .foregroundColor(theme.colors.textSecondary)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                if isClearing {
                    V4Spinner(size: 16)
                } else {
                    Text(verbatim: formatCacheBytes(bytes))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                        .monospacedDigit()
                    Text(verbatim: Self.percent(fraction))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textTertiary)
                        .monospacedDigit()
                        .frame(width: 44, alignment: .trailing)
                    V4Icon("trash", size: .sm)
                        .foregroundColor(bytes > 0 ? theme.colors.danger : theme.colors.textTertiary)
                }
            }
            .padding(.horizontal, 14)
            .frame(minHeight: 46)
            .contentShape(Rectangle())
            .overlay(alignment: .top) {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14)
            }
        }
        .buttonStyle(V4RowPressStyle())
        .disabled(bytes <= 0 || clearing != nil)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.format("v4_storage_clear_category", RedCodeL10n.string(category.titleKey))))
        .accessibilityValue(Text(verbatim: formatCacheBytes(bytes)))
        .accessibilityIdentifier("data-storage-\(category.rawValue)")
    }

    static func percent(_ fraction: Double) -> String {
        guard fraction > 0 else { return "0%" }
        let value = fraction * 100
        return value < 10 ? String(format: "%.1f%%", value) : "\(Int(value.rounded()))%"
    }
}

// MARK: - 数据与存储：自动下载（FR-031）

extension AutoDownloadNetwork {
    var titleKey: String { "v4_auto_download_\(rawValue)" }
}

extension AutoDownloadChatKind {
    var titleKey: String { self == .privateChat ? "v4_auto_download_private" : "v4_auto_download_group" }
    var icon: String { self == .privateChat ? "user" : "users" }
}

extension AutoDownloadMedia {
    var titleKey: String { "v4_auto_download_media_\(rawValue)" }

    var icon: String {
        switch self {
        case .image: "image"
        case .video: "video"
        case .file: "file"
        case .voice: "mic"
        }
    }

    var tint: V4IconTint {
        switch self {
        case .image: .green
        case .video: .red
        case .file: .blue
        case .voice: .orange
        }
    }
}

extension AutoDownloadPolicy {
    /// 行副标题：已启用的媒体（“图片、语音”），都没开时“不自动下载”。
    func summary(_ network: AutoDownloadNetwork, _ chat: AutoDownloadChatKind) -> String {
        let media = enabledMedia(network, chat)
        guard !media.isEmpty else { return RedCodeL10n.string("v4_auto_download_none") }
        return media.map { RedCodeL10n.string($0.titleKey) }.joined(separator: RedCodeL10n.string("v4_list_separator"))
    }

    static func sizeLimitTitle(_ bytes: Int64?) -> String {
        bytes.map(formatCacheBytes) ?? RedCodeL10n.string("v4_auto_download_size_unlimited")
    }
}

/// 自动下载矩阵入口（原型“使用移动网络 / Wi‑Fi 时自动下载”）：每种网络一个分组，私聊 / 群组两行（进入后逐项开关），
/// 文件大小上限与恢复默认。
struct V4AutoDownloadSections: View {
    struct Actions {
        var open: (AutoDownloadNetwork, AutoDownloadChatKind) -> Void = { _, _ in }
        var pickSizeLimit: () -> Void = {}
        var reset: () -> Void = {}
    }

    let policy: AutoDownloadPolicy
    let actions: Actions

    var body: some View {
        ForEach(AutoDownloadNetwork.allCases, id: \.self) { network in
            V4Section(RedCodeL10n.string(network.titleKey)) {
                ForEach(Array(AutoDownloadChatKind.allCases.enumerated()), id: \.element) { index, chat in
                    V4SettingsRow(
                        RedCodeL10n.string(chat.titleKey),
                        subtitle: policy.summary(network, chat),
                        leading: .tinted(chat.icon, chat == .privateChat ? .blue : .green),
                        trailing: .chevron,
                        separator: index > 0
                    ) { actions.open(network, chat) }
                    .accessibilityIdentifier("data-auto-download-\(network.rawValue)-\(chat.rawValue)")
                }
            }
        }
        V4Section(footer: RedCodeL10n.string("v4_auto_download_footer")) {
            V4SettingsRow(
                RedCodeL10n.string("v4_auto_download_size_limit"),
                trailing: .value(AutoDownloadPolicy.sizeLimitTitle(policy.maxFileBytes), chevron: true),
                action: actions.pickSizeLimit
            )
            .accessibilityIdentifier("data-auto-download-size")
            V4SettingsRow(
                RedCodeL10n.string("v4_auto_download_reset"),
                tone: policy == .default ? .normal : .accent,
                separator: true,
                action: policy == .default ? nil : actions.reset
            )
            .opacity(policy == .default ? 0.5 : 1)
            .accessibilityIdentifier("data-auto-download-reset")
        }
    }
}

/// 某网络 × 会话类型下各媒体的自动下载开关。
struct V4AutoDownloadDetailContent: View {
    let network: AutoDownloadNetwork
    let chat: AutoDownloadChatKind
    let policy: AutoDownloadPolicy
    let set: (AutoDownloadMedia, Bool) -> Void

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string(network.titleKey), footer: RedCodeL10n.string("v4_auto_download_footer")) {
                ForEach(Array(AutoDownloadMedia.allCases.enumerated()), id: \.element) { index, media in
                    V4SettingsRow(
                        RedCodeL10n.string(media.titleKey),
                        leading: .tinted(media.icon, media.tint),
                        trailing: .toggle(Binding(get: { policy.isEnabled(network, chat, media) }, set: { set(media, $0) })),
                        separator: index > 0
                    )
                    .accessibilityIdentifier("auto-download-\(media.rawValue)")
                }
            }
        }
    }
}

struct V4AutoDownloadRoute: Identifiable, Hashable {
    let network: AutoDownloadNetwork
    let chat: AutoDownloadChatKind
    var id: String { "\(network.rawValue).\(chat.rawValue)" }
}

struct V4AutoDownloadDetailPage: View {
    @ObservedObject var storage: StorageUsageController
    let route: V4AutoDownloadRoute

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string(route.chat.titleKey)) {
            V4AutoDownloadDetailContent(network: route.network, chat: route.chat, policy: storage.policy) { media, on in
                storage.setAutoDownload(route.network, route.chat, media, on)
            }
        }
        .accessibilityIdentifier("auto-download-screen")
    }
}

// MARK: - 隐私：例外名单（FR-034）

extension PrivacyExceptionRule {
    var titleKey: String {
        switch self {
        case .phoneVisibility: "v4_privacy_exceptions_phone_title"
        case .phoneDiscovery: "v4_privacy_exceptions_discovery_title"
        case .groupInvite: "v4_privacy_exceptions_group_title"
        }
    }

    /// 隐私页例外入口的行名（对应的基础设置）。
    var rowKey: String {
        switch self {
        case .phoneVisibility: "v4_privacy_phone"
        case .phoneDiscovery: "v4_privacy_find_by_phone"
        case .groupInvite: "v4_privacy_group_invite"
        }
    }

    var slug: String {
        switch self {
        case .phoneVisibility: "phone"
        case .phoneDiscovery: "discovery"
        case .groupInvite: "group"
        }
    }
}

/// 例外名单里的一个人（好友资料；不在好友列表里的显示账号 ID）。
struct V4ExceptionPerson: Identifiable, Equatable {
    let id: String
    let name: String
    var subtitle: String?
}

/// 例外名单页：总是允许 / 从不允许两个名单，点按某人可移到另一名单或移除；“添加联系人”进入选人页。
struct V4PrivacyExceptionsContent: View {
    struct Actions {
        var add: ((Bool) -> Void)?
        var select: (V4ExceptionPerson, Bool) -> Void = { _, _ in }
    }

    let always: [V4ExceptionPerson]
    let never: [V4ExceptionPerson]
    let isLoading: Bool
    let actions: Actions

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if isLoading && always.isEmpty && never.isEmpty {
                V4Section { V4SettingsLoadingRow() }
            }
            list(allow: true, people: always, footer: nil)
            list(allow: false, people: never, footer: RedCodeL10n.string("v4_privacy_exceptions_footer"))
        }
    }

    private func list(allow: Bool, people: [V4ExceptionPerson], footer: String?) -> some View {
        let title = RedCodeL10n.string(allow ? "v4_privacy_always_allow" : "v4_privacy_never_allow")
        return V4Section(people.isEmpty ? title : "\(title) · \(people.count)", footer: footer) {
            if people.isEmpty {
                V4SettingsRow(RedCodeL10n.string("v4_privacy_exceptions_empty"), tone: .normal)
                    .opacity(0.6)
            }
            ForEach(Array(people.enumerated()), id: \.element.id) { index, person in
                V4SettingsRow(
                    person.name,
                    subtitle: person.subtitle,
                    leading: .avatar(V4Avatar(name: person.name, size: 36)),
                    separator: index > 0
                ) { actions.select(person, allow) }
                .accessibilityIdentifier("privacy-exception-\(allow ? "always" : "never")-\(person.id)")
            }
            if let add = actions.add {
                V4SettingsRow(
                    RedCodeL10n.string("v4_privacy_exceptions_add"),
                    leading: .icon("plus"),
                    tone: .accent,
                    separator: true
                ) { add(allow) }
                .accessibilityIdentifier("privacy-exception-add-\(allow ? "always" : "never")")
            }
        }
    }
}

/// 选人页：好友列表多选；已在另一名单的人显示所在名单，选中后从另一名单移出（名单互斥）。
struct V4PrivacyExceptionPickerContent: View {
    let people: [V4ExceptionPerson]
    let selected: Set<String>
    let otherListIDs: Set<String>
    let otherListTitle: String
    let toggle: (String) -> Void

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(footer: RedCodeL10n.format("v4_privacy_exception_limit", PrivacyExceptionList.maxUsersPerList)) {
                if people.isEmpty {
                    V4SettingsRow(RedCodeL10n.string("v4_privacy_exceptions_empty")).opacity(0.6)
                }
                ForEach(Array(people.enumerated()), id: \.element.id) { index, person in
                    V4SettingsRow(
                        person.name,
                        subtitle: otherListIDs.contains(person.id) && !selected.contains(person.id) ? otherListTitle : person.subtitle,
                        leading: .avatar(V4Avatar(name: person.name, size: 36)),
                        trailing: .check(selected.contains(person.id)),
                        separator: index > 0
                    ) { toggle(person.id) }
                    .accessibilityAddTraits(selected.contains(person.id) ? .isSelected : [])
                    .accessibilityIdentifier("privacy-exception-pick-\(person.id)")
                }
            }
        }
    }
}

struct V4PrivacyExceptionsPage: View {
    struct PickRoute: Identifiable, Hashable {
        let allow: Bool
        var id: String { allow ? "always" : "never" }
    }

    @ObservedObject var controller: PrivacyExceptionsController
    let rule: PrivacyExceptionRule
    let friends: (@MainActor () -> [FriendInfo])?
    @State private var picking: PickRoute?
    @State private var selected: (V4ExceptionPerson, Bool)?
    @State private var toast: String?

    private var friendList: [FriendInfo] { friends?() ?? [] }

    private func people(_ ids: [String]) -> [V4ExceptionPerson] {
        let byID = Dictionary(friendList.map { ($0.user.id, $0) }, uniquingKeysWith: { first, _ in first })
        return ids.map { id in
            if let friend = byID[id] {
                return V4ExceptionPerson(id: id, name: PeerAccountPresentation.displayName(for: friend))
            }
            return V4ExceptionPerson(id: id, name: id)
        }
    }

    var body: some View {
        let list = controller.list(rule)
        V4SettingsSubpage(RedCodeL10n.string(rule.titleKey)) {
            V4PrivacyExceptionsContent(
                always: people(list.alwaysAllow),
                never: people(list.neverAllow),
                isLoading: controller.isLoading,
                actions: V4PrivacyExceptionsContent.Actions(
                    add: friends == nil ? nil : { picking = PickRoute(allow: $0) },
                    select: { person, allow in selected = (person, allow) }
                )
            )
        }
        .v4ActionSheet(
            isPresented: Binding(get: { selected != nil }, set: { if !$0 { selected = nil } }),
            title: selected?.0.name,
            actions: selected.map { person, allow in
                [
                    V4SheetAction(RedCodeL10n.string(allow ? "v4_privacy_never_allow" : "v4_privacy_always_allow")) {
                        Task { await controller.set(person.id, rule: rule, allow: !allow) }
                    },
                    V4SheetAction(RedCodeL10n.string("v4_privacy_exceptions_remove"), danger: true) {
                        Task { await controller.set(person.id, rule: rule, allow: nil) }
                    },
                ]
            } ?? []
        )
        .redcodeNavigationDestination(item: $picking) { route in
            V4PrivacyExceptionPickerPage(controller: controller, rule: rule, allow: route.allow, friends: friendList)
        }
        .onChange(of: controller.errorMessage) { message in
            guard let message else { return }
            toast = message
            controller.clearError()
        }
        .v4Toast($toast)
        .task { await controller.load() }
        .accessibilityIdentifier("privacy-exceptions-\(rule.slug)")
    }
}

struct V4PrivacyExceptionPickerPage: View {
    @ObservedObject var controller: PrivacyExceptionsController
    let rule: PrivacyExceptionRule
    let allow: Bool
    let friends: [FriendInfo]
    @State private var selection: [String]
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(controller: PrivacyExceptionsController, rule: PrivacyExceptionRule, allow: Bool, friends: [FriendInfo]) {
        self.controller = controller
        self.rule = rule
        self.allow = allow
        self.friends = friends
        let list = controller.list(rule)
        _selection = State(initialValue: allow ? list.alwaysAllow : list.neverAllow)
    }

    private var otherIDs: [String] {
        let list = controller.list(rule)
        return allow ? list.neverAllow : list.alwaysAllow
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string(allow ? "v4_privacy_always_allow" : "v4_privacy_never_allow"), trailing: {
            V4BarButton(.text(RedCodeL10n.string("mine_done"))) { save() }
                .disabled(controller.isSaving)
                .accessibilityIdentifier("privacy-exception-done")
        }) {
            V4PrivacyExceptionPickerContent(
                people: friends
                    .filter { !$0.user.isAccountDeleted }
                    .map { V4ExceptionPerson(id: $0.user.id, name: PeerAccountPresentation.displayName(for: $0)) },
                selected: Set(selection),
                otherListIDs: Set(otherIDs),
                otherListTitle: RedCodeL10n.string(allow ? "v4_privacy_never_allow" : "v4_privacy_always_allow"),
                toggle: toggle
            )
        }
        .v4Toast($toast)
        .accessibilityIdentifier("privacy-exception-picker")
    }

    private func toggle(_ id: String) {
        if let index = selection.firstIndex(of: id) {
            selection.remove(at: index)
        } else if selection.count < PrivacyExceptionList.maxUsersPerList {
            selection.append(id)
        } else {
            toast = RedCodeL10n.format("v4_privacy_exception_limit", PrivacyExceptionList.maxUsersPerList)
        }
    }

    private func save() {
        let chosen = selection
        let other = otherIDs.filter { !chosen.contains($0) }
        Task {
            let ok = await controller.replace(
                rule: rule,
                alwaysAllow: allow ? chosen : other,
                neverAllow: allow ? other : chosen
            )
            if ok {
                dismiss()
            } else if let message = controller.errorMessage {
                toast = message
                controller.clearError()
            }
        }
    }
}

// MARK: - 自动翻译（FR-030）

/// 自动翻译（原型 `translate`）：说明头、接收自动翻译、发出翻译保留原文、翻译为、不翻译的语言（多选）、说明。
struct V4AutoTranslateContent: View {
    struct Actions {
        var setReceive: (Bool) -> Void = { _ in }
        var setKeepOriginal: (Bool) -> Void = { _ in }
        var pickTarget: () -> Void = {}
        var toggleSkip: (AutoTranslationLanguage) -> Void = { _ in }
    }

    /// nil：服务端设置不可用（读取中或旧服务端）。
    let settings: UserSettings?
    let isLoading: Bool
    let actions: Actions

    static func targetTitle(_ code: String?) -> String {
        guard let code, let language = AutoTranslationLanguage(rawValue: code) else {
            return RedCodeL10n.string("v4_auto_translate_follow_ui")
        }
        return RedCodeL10n.string(language.titleKey)
    }

    var body: some View {
        VStack(spacing: 0) {
            V4SettingsHero(icon: "translate", text: RedCodeL10n.string("v4_auto_translate_hero"))
            if let settings {
                V4Section(footer: RedCodeL10n.string("v4_auto_translate_footer")) {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_auto_translate_receive"),
                        trailing: .toggle(Binding(get: { settings.translateReceiveAuto }, set: { actions.setReceive($0) }))
                    )
                    .accessibilityIdentifier("translate-receive")
                    V4SettingsRow(
                        RedCodeL10n.string("v4_auto_translate_keep_original"),
                        trailing: .toggle(Binding(get: { settings.translateKeepOriginal }, set: { actions.setKeepOriginal($0) })),
                        separator: true
                    )
                    .accessibilityIdentifier("translate-keep-original")
                    V4SettingsRow(
                        RedCodeL10n.string("v4_auto_translate_target"),
                        trailing: .value(Self.targetTitle(settings.translateTargetLang), chevron: true),
                        separator: true,
                        action: actions.pickTarget
                    )
                    .accessibilityIdentifier("translate-target")
                }
                V4Section(RedCodeL10n.string("v4_auto_translate_skip"), footer: RedCodeL10n.string("v4_auto_translate_skip_footer")) {
                    ForEach(Array(AutoTranslationLanguage.allCases.enumerated()), id: \.element) { index, language in
                        let on = settings.translateSkipLangs.contains { $0.lowercased() == language.rawValue }
                        V4SettingsRow(
                            RedCodeL10n.string(language.titleKey),
                            trailing: .check(on),
                            separator: index > 0
                        ) { actions.toggleSkip(language) }
                        .accessibilityAddTraits(on ? .isSelected : [])
                        .accessibilityIdentifier("translate-skip-\(language.rawValue)")
                    }
                }
            } else if isLoading {
                V4Section { V4SettingsLoadingRow() }
            } else {
                V4Section {
                    V4SettingsRow(RedCodeL10n.string("v4_settings_server_unsupported")).opacity(0.6)
                }
            }
            V4NoteBar(icon: "info", text: RedCodeL10n.string("v4_auto_translate_note"))
                .padding(.horizontal, 16)
                .padding(.bottom, 14)
        }
    }
}

struct V4AutoTranslateSettingsPage: View {
    @ObservedObject var userSettings: V4UserSettingsController
    @StateObject private var controller: AutoTranslationSettingsController
    @State private var pickingTarget = false
    @State private var toast: String?

    init(userSettings: V4UserSettingsController, api: (any MessagingGapsAPIService)?, token: @escaping @MainActor () -> String?) {
        self.userSettings = userSettings
        _controller = StateObject(wrappedValue: AutoTranslationSettingsController(userSettings: userSettings, api: api, token: token))
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_auto_translate_title")) {
            V4AutoTranslateContent(
                settings: controller.isAvailable ? controller.settings : nil,
                isLoading: userSettings.isLoading || userSettings.support == .unknown,
                actions: V4AutoTranslateContent.Actions(
                    setReceive: { value in Task { await controller.setReceiveAuto(value) } },
                    setKeepOriginal: { value in Task { await controller.setKeepOriginal(value) } },
                    pickTarget: { pickingTarget = true },
                    toggleSkip: { language in Task { await controller.toggleSkipLanguage(language) } }
                )
            )
        }
        .v4ActionSheet(
            isPresented: $pickingTarget,
            title: RedCodeL10n.string("v4_auto_translate_target"),
            actions: targetActions
        )
        .onChange(of: userSettings.message) { message in
            guard let message else { return }
            toast = message
            userSettings.clearMessage()
        }
        .v4Toast($toast)
        .task { await controller.load() }
        .accessibilityIdentifier("auto-translate-screen")
    }

    private var targetActions: [V4SheetAction] {
        let current = controller.settings.translateTargetLang.flatMap(AutoTranslationLanguage.init(rawValue:))
        let options: [AutoTranslationLanguage?] = [nil] + AutoTranslationLanguage.allCases
        return options.map { option in
            V4SheetAction(V4AutoTranslateContent.targetTitle(option?.rawValue), icon: option == current ? "check" : nil) {
                Task { await controller.setTargetLanguage(option) }
            }
        }
    }
}

// MARK: - 反馈（FR-032）

extension FeedbackCategory {
    var titleKey: String { "v4_feedback_category_\(rawValue)" }
}

/// 帮助与反馈（原型 `feedback`，019 扩展）：常见问题、问题类型、描述（≤ 2000）、截图（≤ 4，可删除）、联系方式、
/// 附带诊断日志（默认开，脱敏说明）与设备信息说明、提交；成功 / 失败提示。
struct V4GapsFeedbackContent: View {
    struct Shot: Identifiable, Equatable {
        let id: UUID
        let data: Data
    }

    struct Actions {
        var addScreenshot: () -> Void = {}
        var removeScreenshot: (UUID) -> Void = { _ in }
        var submit: () -> Void = {}
        var done: () -> Void = {}
    }

    @Binding var category: FeedbackCategory
    @Binding var content: String
    @Binding var contact: String
    @Binding var includeLog: Bool
    let showsLogOption: Bool
    let screenshots: [Shot]
    let canAddScreenshot: Bool
    let phase: FeedbackFormController.Phase
    let canSubmit: Bool
    var faqs: [V4FeedbackContent.FAQ] = []
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Group {
            if phase == .submitted {
                V4EmptyState(
                    icon: "check",
                    title: RedCodeL10n.string("feedback_submitted"),
                    message: RedCodeL10n.string("feedback_thanks"),
                    actionTitle: RedCodeL10n.string("mine_done"),
                    action: actions.done
                )
                .accessibilityIdentifier("feedback-success")
            } else {
                form
            }
        }
        .accessibilityIdentifier("feedback-screen")
    }

    private var isSubmitting: Bool { phase == .submitting }

    private var failure: String? {
        if case .failed(let message) = phase { return message }
        return nil
    }

    private var form: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if !faqs.isEmpty {
                V4Section(RedCodeL10n.string("v4_feedback_faq")) {
                    ForEach(Array(faqs.enumerated()), id: \.element.id) { index, faq in
                        V4SettingsRow(faq.title, trailing: .chevron, separator: index > 0, action: faq.action)
                    }
                }
            }
            sectionTitle(RedCodeL10n.string("v4_feedback_category"))
            V4SegmentedControl(
                FeedbackCategory.allCases.map { V4SegmentItem(id: $0, title: RedCodeL10n.string($0.titleKey)) },
                selection: $category
            )
            .padding(.horizontal, 16)
            .padding(.bottom, 14)
            sectionTitle(RedCodeL10n.string("feedback_content"))
            V4GroupTextArea(
                placeholder: RedCodeL10n.string("feedback_content_hint"),
                text: Binding(get: { content }, set: { content = String($0.prefix(FeedbackSubmission.maxContentLength)) }),
                limit: FeedbackSubmission.maxContentLength,
                minHeight: 120,
                identifier: "feedback-content"
            )
            .padding(.bottom, 14)
            sectionTitle(RedCodeL10n.format("v4_feedback_screenshots", FeedbackSubmission.maxScreenshots))
            shots
                .padding(.horizontal, 16)
                .padding(.bottom, 14)
            V4FormField(
                label: RedCodeL10n.string("contact_optional"),
                placeholder: RedCodeL10n.string("contact_hint"),
                text: $contact,
                identifier: "feedback-contact"
            )
            .padding(.bottom, 14)
            V4Section(footer: showsLogOption
                ? RedCodeL10n.string("v4_feedback_attach_log_footer") + "\n" + RedCodeL10n.string("v4_feedback_device_info")
                : RedCodeL10n.string("v4_feedback_device_info")
            ) {
                if showsLogOption {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_feedback_attach_log"),
                        leading: .tinted("file", .gray),
                        trailing: .toggle($includeLog)
                    )
                    .accessibilityIdentifier("feedback-attach-log")
                }
            }
            if let failure {
                V4InlineNotice(text: failure, isError: true, identifier: "feedback-error")
            }
            V4AccountFooterButton(
                title: RedCodeL10n.string(isSubmitting ? "v4_feedback_submitting" : "submit_feedback"),
                enabled: canSubmit,
                busy: isSubmitting,
                identifier: "feedback-submit",
                action: actions.submit
            )
        }
    }

    /// 截图格（原型 `.st-shots`）：已选缩略图（右上角删除）+ “添加”格，最多 4 张。
    private var shots: some View {
        HStack(spacing: 10) {
            ForEach(screenshots) { shot in
                ZStack(alignment: .topTrailing) {
                    Group {
                        if let image = V4ImageData.image(shot.data) {
                            image.resizable().scaledToFill()
                        } else {
                            theme.colors.badgeMuted
                        }
                    }
                    .frame(width: 72, height: 72)
                    .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    Button { actions.removeScreenshot(shot.id) } label: {
                        V4Icon("close", size: .xs)
                            .foregroundColor(.white)
                            .frame(width: 22, height: 22)
                            .background(Circle().fill(Color.black.opacity(0.55)))
                            .padding(4)
                    }
                    .buttonStyle(.plain)
                    .disabled(isSubmitting)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("contacts_remove")))
                    .accessibilityIdentifier("feedback-remove-shot")
                }
            }
            if canAddScreenshot {
                Button(action: actions.addScreenshot) {
                    VStack(spacing: 4) {
                        V4Icon("image_plus", size: .md)
                        Text(verbatim: RedCodeL10n.string("v4_feedback_add_screenshot"))
                            .font(theme.font(.xs))
                            .lineLimit(1)
                            .minimumScaleFactor(0.7)
                    }
                    .foregroundColor(theme.accent.accent)
                    .frame(width: 72, height: 72)
                    .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(theme.surfaces.section))
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.96))
                .disabled(isSubmitting)
                .accessibilityIdentifier("feedback-add-shot")
            }
            Spacer(minLength: 0)
        }
    }

    private func sectionTitle(_ text: String) -> some View {
        Text(verbatim: text.uppercased())
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.textSecondary)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 6, leading: 32, bottom: 6, trailing: 32))
    }
}

struct V4GapsFeedbackPage: View {
    @StateObject private var form: FeedbackFormController
    let diagnostics: NetworkDiagnosticsContext?
    @State private var showsDiagnostics = false
    @State private var showsPicker = false
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(
        api: any FeedbackAPIService,
        token: @escaping @MainActor () -> String?,
        diagnosticLog: (@MainActor () async -> Data?)?,
        diagnostics: NetworkDiagnosticsContext?
    ) {
        _form = StateObject(wrappedValue: FeedbackFormController(
            api: api,
            token: token,
            clientInfo: { FeedbackClientInfo.current() },
            diagnosticLog: diagnosticLog
        ))
        self.diagnostics = diagnostics
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("feedback")) {
            V4GapsFeedbackContent(
                category: $form.category,
                content: $form.content,
                contact: Binding(get: { form.contact }, set: { form.contact = String($0.prefix(FeedbackForm.maxContactLength)) }),
                includeLog: $form.includeDiagnosticLog,
                showsLogOption: form.canAttachLog,
                screenshots: form.screenshots.map { .init(id: $0.id, data: $0.data) },
                canAddScreenshot: form.canAddScreenshot,
                phase: form.phase,
                canSubmit: form.canSubmit,
                faqs: diagnostics == nil ? [] : [
                    .init(id: "network", title: RedCodeL10n.string("network_diagnostics")) { showsDiagnostics = true },
                ],
                actions: V4GapsFeedbackContent.Actions(
                    addScreenshot: { showsPicker = true },
                    removeScreenshot: { form.removeScreenshot(id: $0) },
                    submit: { Task { await form.submit() } },
                    done: { dismiss() }
                )
            )
        }
        .onChange(of: form.content) { _ in form.resetPhase() }
        .redcodeNavigationDestination(isPresented: $showsDiagnostics) {
            if let diagnostics {
                NetworkDiagnosticsView(context: diagnostics, backLabel: RedCodeL10n.string("back_to_settings"))
            }
        }
        #if canImport(PhotosUI) && canImport(UIKit)
        .sheet(isPresented: $showsPicker) {
            ReportImagePicker(limit: max(FeedbackSubmission.maxScreenshots - form.screenshots.count, 1)) { payloads, failed in
                Task { @MainActor in addPicked(payloads, failed: failed) }
            }
        }
        #endif
        .v4Toast($toast)
        .accessibilityIdentifier("feedback-page")
    }

    /// 选中的图片统一压成 JPEG 后加入（超过 4 张的部分忽略）；读取或压缩失败时提示。
    private func addPicked(_ payloads: [ReportAttachmentPayload], failed: Bool) {
        var added = 0
        for payload in payloads where form.canAddScreenshot {
            if let jpeg = V4ImageData.feedbackJPEG(payload.data) {
                form.addScreenshot(jpeg, contentType: "image/jpeg")
                added += 1
            }
        }
        if failed || added < min(payloads.count, FeedbackSubmission.maxScreenshots) {
            toast = RedCodeL10n.string("report_screenshot_read_failed")
        }
    }
}
