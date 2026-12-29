import SwiftUI
import AVKit
import PhotosUI
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

extension ChatDetailView {
    /// 输入区（v4，原型 `chat.js` 的 `composer` / `.cdock`）：悬浮在壁纸上的玻璃圆钮与输入胶囊——
    /// 附件键 · 输入框（内含表情键）· 发送 / 按住录音键；上方依次是编辑条、引用条、链接预览条、待发送附件等，
    /// 打开表情键时下方是表情 / 贴纸面板（`V4EmojiPanel`）。附件面板与录音覆盖层由聊天页叠加（见 `ChatDetailView`）。
    /// 发送、编辑保存、上传、录音沿用原有控制器。
    var composer: some View {
        VStack(spacing: 8) {
            if let editing = messageActions.editingMessage {
                editBar(editing)
            }

            if let quoted = controller.quotedMessage {
                V4ComposerBar(
                    icon: "reply",
                    title: RedCodeL10n.format(
                        "chat_reply_to",
                        senderDisplayName(senderID: quoted.senderID, rawName: quoted.senderName)
                    ),
                    text: quoted.replyPreviewText,
                    closeIdentifier: "composer-quote-close"
                ) {
                    controller.clearQuote()
                }
            }

            sendTranslationBar

            if messageActions.editingMessage == nil, let resolution = linkPreviewDraft.resolution {
                V4LinkPreviewComposerBar(resolution: resolution) {
                    linkPreviewDraft.dismiss()
                }
            }

            if !pendingFiles.isEmpty {
                VStack(spacing: 4) {
                    PendingAttachmentStrip(files: pendingFiles) { file in
                        pendingFiles.removeAll { $0.localURL == file.localURL }
                        imageVariants = imageVariants.pruned(keeping: pendingFiles)
                        if !imageVariants.hasSwitchableImage(in: pendingFiles) { sendOriginalImages = false }
                    }
                    if imageVariants.hasSwitchableImage(in: pendingFiles) {
                        originalImageToggle
                    }
                }
                .padding(10)
                .background(composerCard)
            }

            mentionSuggestionPanel

            transcriptionStatusRow

            #if canImport(UIKit)
            if messageActions.editingMessage == nil {
                HStack {
                    PasteboardImageChip(
                        onPasted: { file in Task { await addPickedImage(file) } },
                        onError: { controller.setErrorMessage($0) }
                    )
                    Spacer(minLength: 0)
                }
            }
            #endif

            HStack(alignment: .bottom, spacing: 8) {
                V4ComposerRoundButton(
                    icon: "clip",
                    label: RedCodeL10n.string("chat_open_more_actions"),
                    identifier: "composer-more"
                ) {
                    openAttachSheet()
                }
                .disabled(voiceHold.isActive)
                .opacity(voiceHold.isActive ? 0.3 : 1)

                inputCapsule

                trailingButton
            }

            if showEmojiPalette {
                emojiPanel
                    .padding(.horizontal, -10)
                    .padding(.bottom, -6)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        .padding(.horizontal, 10)
        .padding(.top, 6)
        .padding(.bottom, 6)
        .translationDisclosureAlert(
            isPresented: Binding(
                get: { sendTranslation.pendingDisclosure },
                set: { if !$0 { sendTranslation.dismissDisclosure() } }
            ),
            onConfirm: {
                sendTranslation.confirmDisclosure()
                send()
            },
            onDismiss: { sendTranslation.dismissDisclosure() }
        )
        .onChange(of: activeInputText) { _ in refreshMentionSuggestions() }
        .onChange(of: groupMembers) { _ in rebuildMentionRoster() }
        .onChange(of: canMentionAll) { _ in refreshMentionSuggestions() }
        .onChange(of: mentionDismissedText) { _ in refreshMentionSuggestions() }
        .onAppear { rebuildMentionRoster() }
        .fileImporter(
            isPresented: $isFileImporterPresented,
            allowedContentTypes: [.item],
            allowsMultipleSelection: true
        ) { result in
            handleFileImport(result)
        }
        #if canImport(UIKit)
        .sheet(isPresented: $isPhotoPickerPresented) {
            PhotoPickerView(selectionLimit: 6) { results in
                Task {
                    await handlePhotoPickerResults(results)
                }
            }
        }
        .fullScreenCover(isPresented: $isCameraPresented) {
            CameraCaptureView(
                onCapture: { capture in
                    isCameraPresented = false
                    Task { await handleCameraCapture(capture) }
                },
                onCancel: { isCameraPresented = false },
                onFailure: {
                    isCameraPresented = false
                    toastMessage = RedCodeL10n.string("media_save_failed")
                }
            )
            .ignoresSafeArea()
        }
        .v4PermissionGuide(.camera, isPresented: $isCameraGuidePresented)
        #endif
        .sheet(isPresented: $isStickerStorePresented, onDismiss: reloadStickerPacks) {
            if let stickerController {
                AppNavigationContainer {
                    StickerStoreView(flow: StickerFlow(stickers: stickerController) { authController.session?.token })
                }
            }
        }
        .onChange(of: showEmojiPalette) { isShown in
            if isShown {
                loadStickerPacksIfNeeded()
            }
        }
        .onChange(of: draftText) { text in
            linkPreviewDraft.textChanged(text, token: authController.session?.token)
        }
    }

    private var hasSendableContent: Bool {
        !draftText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || !pendingFiles.isEmpty
    }

    private var sendDisabled: Bool {
        controller.isSending || isPreparingMedia || isPreflightingSend || messageActions.isSavingEdit
            || sendTranslation.isBusy
    }

    /// 输入区里实底卡片的背景（待发送附件）：圆角 16 的 --bg。
    private var composerCard: some View {
        RoundedRectangle(cornerRadius: 16, style: .continuous)
            .fill(theme.colors.bg)
            .shadow(
                color: theme.colors.bubbleShadow.color,
                radius: theme.colors.bubbleShadow.blur / 2,
                x: theme.colors.bubbleShadow.offsetX,
                y: theme.colors.bubbleShadow.offsetY
            )
    }

    /// 输入胶囊：输入框 + 内嵌表情键（外观见 `V4ComposerCapsule`）。
    private var inputCapsule: some View {
        V4ComposerCapsule(emojiActive: showEmojiPalette, emojiDisabled: voiceHold.isActive) {
            withAnimation(V4Motion.eased(0.24)) {
                showEmojiPalette.toggle()
            }
            if showEmojiPalette { showMorePanel = false }
        } input: {
            composerInput
        }
    }

    /// 右侧键（原型 `.cbtn.send`）：编辑态为主色“✓”保存；有内容时为主色发送键；否则是按住录音的麦克风键。
    @ViewBuilder
    private var trailingButton: some View {
        if let editing = messageActions.editingMessage {
            V4ComposerRoundButton(
                icon: "check",
                label: RedCodeL10n.string("chat_save"),
                identifier: "message-edit-save-\(editing.id)",
                filled: true,
                isBusy: messageActions.isSavingEdit
            ) {
                saveEdit()
            }
            .disabled(
                messageActions.editDraft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                    || messageActions.isSavingEdit
            )
        } else if hasSendableContent {
            V4ComposerRoundButton(
                icon: "send",
                label: RedCodeL10n.string("chat_send_message"),
                identifier: "chat.composer.send",
                filled: true,
                isBusy: controller.isSending
            ) {
                send()
            }
            .disabled(sendDisabled)
        } else if staticRendering {
            V4ComposerRoundButton(icon: "mic", label: RedCodeL10n.string("hold_to_record"), identifier: "composer-voice") {}
        } else {
            V4VoiceMicButton(recorder: voiceHold, enabled: mediaAPI != nil && !isPreparingMedia)
                .opacity(mediaAPI == nil || isPreparingMedia ? 0.45 : 1)
        }
    }

    // MARK: 表情 / 贴纸面板

    private var emojiPanel: some View {
        V4EmojiPanel(
            tab: $emojiPanelTab,
            recentEmoji: emojiRecents.emoji,
            stickers: V4StickerPanelModel(packs: stickerController?.myPacks ?? [], recentKeys: emojiRecents.stickers),
            isLoadingStickers: stickerController?.isLoading ?? (makeEmojiStickerController != nil),
            resolveSticker: stickerResolver,
            onEmoji: insertEmoji,
            onBackspace: deleteBackward,
            onSticker: sendSticker,
            onAddStickers: stickerController == nil ? nil : { isStickerStorePresented = true }
        )
    }

    private var stickerResolver: ((EmojiItem) async -> URL?)? {
        guard let stickerController, let token = authController.session?.token else { return nil }
        return { item in await stickerController.resolveEmojiImage(item: item, token: token) }
    }

    /// 插入自绘表情（存 Unicode 字符，v3 兼容）并记入最近使用。
    func insertEmoji(_ emoji: String) {
        if messageActions.editingMessage != nil {
            messageActions.editDraft.append(emoji)
        } else {
            draftText.append(emoji)
        }
        emojiRecents.recordEmoji(emoji)
    }

    /// 面板里的删除键：删掉最后一个字形簇（一个表情算一个）。
    func deleteBackward() {
        if messageActions.editingMessage != nil {
            if !messageActions.editDraft.isEmpty { messageActions.editDraft.removeLast() }
        } else if !draftText.isEmpty {
            draftText.removeLast()
        }
    }

    private func reloadStickerPacks() {
        guard let stickerController, let token = authController.session?.token else { return }
        Task { await stickerController.load(token: token) }
    }

    // MARK: 附件面板

    func openAttachSheet() {
        showEmojiPalette = false
        if attachTab == .poll, !showsPollTab { attachTab = .photos }
        withAnimation(V4Motion.eased(0.24)) { showMorePanel = true }
    }

    func closeAttachSheet() {
        withAnimation(V4Motion.eased(0.2)) { showMorePanel = false }
    }

    private var showsPollTab: Bool {
        chat.roomType == .group && canCreatePolls && controller.polls != nil && messageActions.editingMessage == nil
    }

    /// 附件面板的“拍照或录像”（仅 iOS 有系统相机）。
    private var cameraEntryAction: (() -> Void)? {
        #if canImport(UIKit)
        return { openCamera() }
        #else
        return nil
        #endif
    }

    /// 附件面板（聊天页叠加在最上层）：相册 / 文件沿用系统选择器，投票沿用现有建投票入口。
    var attachSheet: some View {
        V4AttachSheet(
            tab: $attachTab,
            showsPoll: showsPollTab,
            sendOriginal: Binding(
                get: { sendOriginalImages },
                set: { on in
                    // 已有待发送图片时走原有切换（换版本、超限提示）；否则只记下选择，之后选的图按它处理。
                    if pendingFiles.isEmpty { sendOriginalImages = on } else { setSendOriginalImages(on) }
                }
            ),
            enabled: mediaAPI != nil && !isPreparingMedia,
            onPickPhotos: {
                closeAttachSheet()
                isPhotoPickerPresented = true
            },
            onPickFiles: {
                closeAttachSheet()
                isFileImporterPresented = true
            },
            onCapture: cameraEntryAction,
            onClose: closeAttachSheet
        ) {
            if let polls = controller.polls {
                VStack(alignment: .leading, spacing: 12) {
                    HStack(spacing: 12) {
                        PollComposeButton(controller: polls, sending: controller.isSending || isPreparingMedia) {
                            guard let token = authController.session?.token else { return }
                            await controller.refreshPollHistory(token: token)
                        }
                        .frame(width: 52, height: 52)
                        .background(theme.accent.accentSoft)
                        .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
                        Text(RedCodeL10n.string("v4_attach_new_poll"))
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                        Spacer(minLength: 0)
                    }
                    ChatPollBar(controller: polls, sending: controller.isSending || isPreparingMedia) {
                        guard let token = authController.session?.token else { return }
                        await controller.refreshPollHistory(token: token)
                    }
                }
            }
        }
    }

    /// 当前正在编辑的文本（编辑态为编辑草稿，否则为普通草稿）。
    var activeInputText: String {
        messageActions.editingMessage != nil ? messageActions.editDraft : draftText
    }

    /// D13：按当前输入、成员索引与权限更新候选（私聊、已被 Esc / 点空白关闭、无匹配时为 nil）。
    /// 只在输入文字、成员列表、权限或关闭状态变化时调用，不放在 body 里。
    func refreshMentionSuggestions() {
        let text = activeInputText
        let next: GroupMention.Suggestions? = mentionDismissedText == text ? nil : GroupMention.suggestions(
            text: text,
            roster: mentionRoster,
            currentUserID: currentUserID,
            isGroup: chat.roomType == .group,
            canMentionAll: canMentionAll
        )
        if next != mentionSuggestions { mentionSuggestions = next }
    }

    func rebuildMentionRoster() {
        mentionRoster = GroupMention.Roster(members: groupMembers)
        refreshMentionSuggestions()
    }

    /// 本人在服务端被 @ 匹配的 token（username / nickname），用于气泡里高亮 @我。
    /// 优先取群成员列表里本人那一行（服务端按成员信息匹配 @），取不到再退回登录会话里的资料。
    var mentionKeys: Set<String> {
        if let me = groupMembers.first(where: { $0.userID == currentUserID }) {
            return GroupMention.selfKeys(username: me.username, nickname: me.nickname)
        }
        guard let user = authController.session?.user else { return [] }
        return GroupMention.selfKeys(username: user.username, nickname: user.nickname)
    }

    /// 关闭候选：记下当前文本，继续输入（文本变化）后重新出现。
    func dismissMentionSuggestions() {
        guard mentionSuggestions != nil else { return }
        mentionDismissedText = activeInputText
    }

    /// 选中一行：写回输入框（成员 `@username `，所有人沿用本地化记号）。
    func applyMention(_ row: GroupMention.Row, suggestions: GroupMention.Suggestions) {
        let completed = GroupMention.apply(row, to: activeInputText, suggestions: suggestions)
        if messageActions.editingMessage != nil {
            messageActions.editDraft = completed
        } else {
            draftText = completed
        }
        mentionSelection = 0
    }

    /// 回车确认当前选中行；返回是否消费了回车（候选显示时回车只确认，不发送）。
    /// 现算而不读缓存：硬件回车会先瞬间写入换行再撤回，缓存的候选可能还没跟上。
    @discardableResult
    func confirmMentionSelection() -> Bool {
        guard let completed = GroupMention.textAfterReturn(
            text: activeInputText,
            roster: mentionRoster,
            currentUserID: currentUserID,
            isGroup: chat.roomType == .group,
            canMentionAll: canMentionAll,
            selection: mentionSelection,
            dismissedText: mentionDismissedText
        ) else { return false }
        if messageActions.editingMessage != nil {
            messageActions.editDraft = completed
        } else {
            draftText = completed
        }
        mentionSelection = 0
        return true
    }

    /// 输入栏上方的 @ 候选面板：头像 + 昵称 + `@用户名`；点选或外接键盘上下键 / 回车确认，Esc / 点空白关闭。
    @ViewBuilder
    var mentionSuggestionPanel: some View {
        if !staticRendering, let suggestions = mentionSuggestions {
            let selected = min(max(mentionSelection, 0), suggestions.rows.count - 1)
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(spacing: 0) {
                        ForEach(Array(suggestions.rows.enumerated()), id: \.element.id) { index, row in
                            mentionRow(row, isSelected: index == selected, suggestions: suggestions)
                                .id(row.id)
                        }
                    }
                }
                .frame(maxHeight: 224)
                .onChange(of: selected) { index in
                    guard suggestions.rows.indices.contains(index) else { return }
                    proxy.scrollTo(suggestions.rows[index].id)
                }
            }
            .background(V4GlassBackground(RoundedRectangle(cornerRadius: 16, style: .continuous), style: .bar))
            .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("chat.composer.mention-panel")
            .onAppear { startMentionKeyboard() }
            .onDisappear { mentionKeyboard.stop() }
            // 关键字变化后回到首行。
            .onChange(of: suggestions.keyword) { _ in mentionSelection = 0 }
        }
    }

    private func mentionRow(
        _ row: GroupMention.Row,
        isSelected: Bool,
        suggestions: GroupMention.Suggestions
    ) -> some View {
        Button {
            applyMention(row, suggestions: suggestions)
        } label: {
            HStack(spacing: 10) {
                switch row {
                case .all:
                    ZStack {
                        Circle().fill(theme.accent.accent.opacity(0.15))
                        V4Icon("at", size: .sm).foregroundColor(theme.accent.accent)
                    }
                    .frame(width: 32, height: 32)
                    Text(RedCodeL10n.string("chat_mention_all_suggestion"))
                        .font(theme.font(.md, weight: .medium))
                        .foregroundColor(theme.accent.accent)
                        .lineLimit(1)
                case .member(let candidate):
                    V4ChatAvatarView(
                        subject: .user(id: candidate.member.userID),
                        objectKey: candidate.member.avatarObjectKey,
                        avatarURL: candidate.member.avatarURL,
                        name: candidate.title,
                        colorSeed: candidate.member.userID,
                        size: 32,
                        context: avatarContext
                    )
                    VStack(alignment: .leading, spacing: 0) {
                        Text(verbatim: candidate.title)
                            .font(theme.font(.md, weight: .medium))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        if candidate.subtitle != "@\(candidate.title)" {
                            Text(verbatim: candidate.subtitle)
                                .font(theme.font(.xs))
                                .foregroundColor(theme.colors.textSecondary)
                                .lineLimit(1)
                        }
                    }
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 12)
            .frame(maxWidth: .infinity, minHeight: 46, alignment: .leading)
            .background(isSelected ? theme.accent.accent.opacity(0.12) : Color.clear)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(row == .all ? "chat.composer.mention-all" : "chat.composer.mention-\(row.id)")
    }

    private func startMentionKeyboard() {
        mentionKeyboard.start { delta in
            guard let suggestions = mentionSuggestions else { return }
            mentionSelection = GroupMention.movedSelection(
                from: mentionSelection, delta: delta, count: suggestions.rows.count
            )
        }
    }

    @ViewBuilder
    var composerInput: some View {
        if staticRendering {
            // 离屏快照画不了平台输入框：改画静态文字。
            V4ComposerStaticInput(text: activeInputText)
        } else {
            Group {
                if #available(iOS 16.0, macOS 13.0, *) {
                    TextField(
                        "",
                        // 021 FR-020：外接键盘回车发送、Shift+回车换行（没有外接键盘时不拦截）。
                        // 只有附件时回车也发送；发送在下一轮主循环（见 `v4HardwareReturnSends`）。
                        // 与发送键同一禁用条件：发送中 / 附件处理中回车不重复发送。
                        text: inputBinding.v4HardwareReturnSends(hasAttachments: { !pendingFiles.isEmpty }) {
                            // D13：@ 候选显示时回车确认选中项，不发送。
                            if confirmMentionSelection() { return }
                            if !sendDisabled { send() }
                        },
                        prompt: Text(RedCodeL10n.string("v4_chat_input_placeholder")).foregroundColor(theme.colors.textSecondary),
                        axis: .vertical
                    )
                    .lineLimit(1...4)
                } else {
                    TextField(RedCodeL10n.string("v4_chat_input_placeholder"), text: inputBinding)
                }
            }
            .textFieldStyle(.plain)
            .font(theme.font(.md))
            .foregroundColor(theme.colors.text)
            .accentColor(theme.accent.accent)
            // 输入框自身至少 44pt 高（无障碍审计：原先只有一行字高，点胶囊上下边缘不会聚焦）。
            .padding(.vertical, 11)
            .frame(minHeight: 44)
            .contentShape(Rectangle())
            .accessibilityIdentifier("chat.composer.input")
            .onSubmit {
                if confirmMentionSelection() { return }
                if !sendDisabled { send() }
            }
        }
    }

    /// 编辑态下输入框编辑的是 `messageActions.editDraft`，否则是普通草稿。
    private var inputBinding: Binding<String> {
        if messageActions.editingMessage != nil {
            return Binding(get: { messageActions.editDraft }, set: { messageActions.editDraft = $0 })
        }
        return $draftText
    }

    /// 编辑条（原型 `.cbar[data-bar="edit"]`）：铅笔图标 + “编辑消息” + 原文；关闭即取消，保存用右侧的“✓”键（走 PATCH）。
    private func editBar(_ message: ChatMessage) -> some View {
        V4ComposerBar(
            icon: "edit",
            title: RedCodeL10n.string("chat_edit_message"),
            text: RedCodeUserText.localizedSummary(message.content),
            error: messageActions.errorMessage,
            closeIdentifier: "message-edit-cancel-\(message.id)"
        ) {
            messageActions.cancelEdit()
        }
        .accessibilityIdentifier("message-edit-bar")
    }

    /// 发贴纸：沿用 v3 的下载 + 上传 + 发送；image 部件带 `extra.sticker`（011 FR-020），并记入最近使用。
    /// 面板保持打开（同 Telegram，可连续发送）。
    func sendSticker(_ item: EmojiItem) {
        guard let session = authController.session,
              let stickerController else {
            return
        }
        let sticker = V4StickerPanelModel.stickerRef(for: item, in: stickerController.myPacks)
        if let sticker { emojiRecents.recordSticker(packID: sticker.packID, itemID: sticker.itemID) }
        Task {
            do {
                guard let fileURL = await stickerController.resolveEmojiImage(item: item, token: session.token) else {
                    controller.setErrorMessage(RedCodeL10n.string("chat_sticker_load_failed"))
                    return
                }
                let prepared = try MediaUploadPreparer.prepareFile(
                    at: fileURL,
                    kind: .image,
                    fileName: item.preparedUploadFileName,
                    contentType: item.preferredImageContentType
                )
                _ = try await controller.sendPreparedMedia(
                    files: [prepared],
                    token: session.token,
                    currentUserID: session.user.id,
                    currentUserName: session.user.displayName,
                    sticker: sticker
                )
            } catch {
                controller.setErrorMessage(RedCodeUserText.message(for: error))
            }
        }
    }
}

/// 输入区的 44pt 圆钮（原型 `.cbtn`）：玻璃底；`filled` 为主色实底白图标（发送 / 保存）。
struct V4ComposerRoundButton: View {
    let icon: String
    let label: String
    let identifier: String
    var filled = false
    var isBusy = false
    let action: () -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.isEnabled) private var isEnabled

    var body: some View {
        Button(action: action) {
            ZStack {
                if filled {
                    Circle().fill(theme.accent.accent.opacity(isEnabled ? 1 : 0.45))
                } else {
                    V4GlassBackground(Circle(), style: .bar)
                }
                if isBusy {
                    ProgressView().progressViewStyle(CircularProgressViewStyle(tint: filled ? .white : theme.accent.accent))
                } else {
                    V4Icon(icon, size: .md).foregroundColor(filled ? .white : theme.colors.text)
                }
            }
            .frame(width: 44, height: 44)
            .contentShape(Circle())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.92))
        .accessibilityLabel(label)
        .accessibilityIdentifier(identifier)
    }
}

/// 引用 / 编辑条（原型 `.cbar.glass`）：最小高度 48、圆角 16；左侧主色图标，中间 2pt 主色竖线 + 标题与摘要，右侧关闭。
struct V4ComposerBar: View {
    let icon: String
    let title: String
    let text: String
    var error: String? = nil
    let closeIdentifier: String
    let onClose: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            V4Icon(icon, size: .md).foregroundColor(theme.accent.accent)
            VStack(alignment: .leading, spacing: 0) {
                Text(verbatim: title)
                    .font(theme.font(.sm, weight: .semibold))
                    .foregroundColor(theme.accent.accent)
                    .lineLimit(1)
                Text(verbatim: text)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                if let error {
                    Text(verbatim: error)
                        .font(theme.font(.xs))
                        .foregroundColor(theme.colors.danger)
                        .lineLimit(2)
                }
            }
            .padding(.leading, 8)
            .frame(maxWidth: .infinity, alignment: .leading)
            .overlay(alignment: .leading) {
                theme.accent.accent.frame(width: 2)
            }
            Button(action: onClose) {
                V4Icon("close", size: .sm)
                    .foregroundColor(theme.colors.icon)
                    .frame(width: 34, height: 34)
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(RedCodeL10n.string("chat_close"))
            .accessibilityIdentifier(closeIdentifier)
        }
        .padding(.leading, 12)
        .padding(.trailing, 6)
        .padding(.vertical, 6)
        .frame(minHeight: 48)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 16, style: .continuous), style: .bar))
    }
}
