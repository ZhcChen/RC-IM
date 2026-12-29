import SwiftUI
import RedCodeNetworking
import RedCodeStorage

/// 送达状态图标（对照 Android `messageDeliveryIcon`）：已删除不显示；发送中/已送达只对己方；失败沿用本地发送态。
enum MessageDeliveryIcon: Equatable {
    case none, sending, delivered, failed

    static func resolve(isSelf: Bool, isDeleted: Bool, status: ChatMessageStatus?) -> MessageDeliveryIcon {
        if isDeleted { return .none }
        if status == .failed { return .failed }
        guard isSelf else { return .none }
        switch status {
        case .sending?: return .sending
        case .sent?, .read?, .none: return status == nil ? .none : .delivered
        case .failed?, .deleted?: return .none
        }
    }
}

/// 聊天消息行（v4，原型 `ChatlyRender.messageList`）：
/// 系统 / 撤回提示为居中胶囊；其余为带尾巴的圆角气泡，时间与送达状态内嵌在右下角。
///
/// 一条消息画成哪种气泡由 `V4BubbleKind` 决定，连续消息的合并（发送者名、头像、尾巴、行距）由 `layout` 决定；
/// 两者都是纯逻辑（`V4ChatTimeline`）。附件加载、预览、上传进度、翻译、投票等行为沿用原有实现。
struct MessageBubble: View {
    let message: ChatMessage
    let isSelf: Bool
    let roomID: String
    let token: String?
    let mediaAPI: (any MediaAPIService)?
    let attachmentCache: AttachmentFileCache?
    let pollController: PollController?
    let resolveAttachment: ((ChatMessageAttachment) async throws -> URL?)?
    let resolveThumbnail: ((ChatMessageAttachment) async throws -> URL?)?
    let onReactionTap: ((String) -> Void)?

    var currentUserID: String = ""
    var isGroup: Bool = false
    var isHighlighted: Bool = false
    var translation: MessageTranslation? = nil
    var onToggleTranslation: (() -> Void)? = nil
    var onRetryTranslation: (() -> Void)? = nil
    var onOpenReads: (() -> Void)? = nil
    var onRetry: (() -> Void)? = nil
    /// 上传中的本地附件消息：进度对象（仅进度子视图观察）与取消动作。
    var uploadProgress: MessageUploadProgress? = nil
    var onCancelUpload: (() -> Void)? = nil
    /// 本会话消息：全屏预览据此左右翻页浏览所有图片/视频。
    var previewMessages: [ChatMessage] = []
    /// 群内直接联系：点发送者头像/名称弹资料卡或提示；为 nil 时头像与名称不可点。
    var onSenderTap: (() -> Void)? = nil
    /// 发送者显示名覆盖（好友备注优先；开启「群成员资料仅群主/管理员可见」时不回落账号）；nil 用消息原值。
    var senderDisplayName: String? = nil
    /// 引用卡片发送者显示名解析，口径同 `senderDisplayName`；nil 用引用原值。
    var quoteSenderName: ((ChatMessageQuote) -> String)? = nil
    /// 全屏预览翻页时其他消息的发送者显示名解析，口径同 `senderDisplayName`；nil 用消息原值。
    var messageSenderName: ((ChatMessage) -> String)? = nil
    /// 正文片段（邮箱/电话/卡号）从操作面板复制后的提示。
    var onEntityCopied: (() -> Void)? = nil
    /// 本人刚撤回的纯文本：撤回胶囊后的“重新编辑”（011 T052）；nil 不显示。
    var onReedit: (() -> Void)? = nil
    /// 群公告“已更新”系统消息后的“查看”：打开本群公告页；nil 时不显示入口。
    var onOpenGroupAnnouncement: (() -> Void)? = nil

    /// 时间线里的合并排版；nil 时按单条消息处理（有尾巴，群聊他人消息带名字与头像）。
    var layout: V4MessageLayout? = nil
    /// 发送者的群成员资料（头像）与角色标签（“管理员” / “群主”）。
    var senderMember: RoomMember? = nil
    var senderRoleLabel: String? = nil
    /// 自己的显示名（引用自己消息时显示）。
    var currentUserName: String = ""
    /// 本人的 @ 匹配 token（username / nickname 规整后，D13）：群文本里 @本人 与 @所有人 一样强调显示。
    var currentUserMentionKeys: Set<String> = []
    /// 024：把正文里的 `@token`（小写）对应到被 @ 的群成员 ID；nil 或对应不到时 @名字 不可点。
    var mentionMemberResolver: ((String) -> String?)? = nil
    /// 024：点击能对应到成员的 `@名字`：参数是成员用户 ID（打开资料卡 / 受限提示）。
    var onMentionTap: ((String) -> Void)? = nil
    /// 转发来源文字（“转发自 X”）；nil 表示不是转发消息。
    var forwardText: String? = nil
    var avatarContext: ChatAvatarContext = .empty

    /// 会话内搜索：当前结果所在的消息（命中片段用实底高亮）。
    var isSearchCurrent: Bool = false

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap
    @Environment(\.v4ChatContentWidth) private var contentWidth
    @Environment(\.v4SearchHighlight) private var searchHighlight
    @Environment(\.v4LinkPreviewServices) private var linkPreviewServices

    private var resolvedLayout: V4MessageLayout {
        if let layout { return layout }
        let groupIncoming = isGroup && !isSelf
        return V4MessageLayout(
            kind: V4BubbleKind.resolve(message, pollsAvailable: pollController != nil),
            isOutgoing: isSelf,
            showsSenderName: groupIncoming,
            showsAvatar: groupIncoming,
            reservesAvatarSpace: groupIncoming,
            hasTail: true
        )
    }

    private var senderLabel: String { senderDisplayName ?? message.senderName }
    private var isFailed: Bool { message.status == .failed }
    private var messageText: String { V4MessageText.displayText(message) }
    private var visibleReactions: [MessageReactionSummary] {
        // 保留原文（已撤回 / 对方已删除或清空聊天记录）不显示也不能点表态（019 FR-012，与 macOS 一致）。
        guard !message.isRetainedReveal else { return [] }
        return message.reactions.filter { !$0.reactionKey.isEmpty && $0.count > 0 }
    }
    private var attachmentParts: [ChatMessagePart] {
        message.parts.filter { $0.attachment != nil && $0.isSupported }
    }

    var body: some View {
        let layout = resolvedLayout
        switch layout.kind {
        case .system:
            systemNotice
        case .recalled(let byAdmin):
            let notice = V4RecallNotice.kind(for: message, currentUserID: currentUserID, senderName: senderLabel)
            V4ChatPill(
                text: V4RecallNotice.text(for: notice),
                actionLabel: notice == .bySelf && onReedit != nil ? RedCodeL10n.string("v4_recall_reedit") : nil,
                actionIdentifier: "message-recall-reedit-\(message.id)",
                onAction: notice == .bySelf ? onReedit : nil
            )
            .accessibilityElement(children: onReedit != nil && notice == .bySelf ? .contain : .combine)
            .accessibilityIdentifier(byAdmin ? "message-recalled-by-admin-\(message.id)" : "message-recalled-\(message.id)")
        default:
            row(layout)
        }
    }

    /// 系统消息胶囊。群公告系统消息按界面语言本地化；“已更新”时胶囊内追加可点的“查看”打开本群公告页。
    @ViewBuilder
    private var systemNotice: some View {
        if let notice = GroupAnnouncementSystemNotice.parse(message) {
            if notice.offersViewAction, let onOpenGroupAnnouncement {
                V4ChatPill(
                    text: notice.localizedText(),
                    actionLabel: RedCodeL10n.string("chat_system_group_announcement_view"),
                    actionIdentifier: "message-system-announcement-view-\(message.id)",
                    onAction: onOpenGroupAnnouncement
                )
                .accessibilityElement(children: .contain)
                .accessibilityIdentifier("message-system-\(message.id)")
            } else {
                V4ChatPill(text: notice.localizedText())
                    .accessibilityElement(children: .combine)
                    .accessibilityIdentifier("message-system-\(message.id)")
            }
        } else {
            V4ChatPill(text: RedCodeUserText.localizedSummary(message.content.trimmingCharacters(in: .whitespacesAndNewlines)))
                .accessibilityElement(children: .combine)
                .accessibilityIdentifier("message-system-\(message.id)")
        }
    }

    // MARK: 行

    /// 019 FR-011：按权益保留的原文淡化显示，下方标“已撤回 / 对方已删除聊天记录 / 对方已清空聊天记录”。
    @ViewBuilder
    private func retainedWrapped<Content: View>(_ content: Content) -> some View {
        if let label = message.retainedLabel {
            VStack(alignment: isSelf ? .trailing : .leading, spacing: 3) {
                content.opacity(0.62)
                V4RetainedTag(label: label, isOutgoing: isSelf)
            }
            .accessibilityIdentifier("message-retained-\(message.id)")
        } else {
            content
        }
    }

    private func row(_ layout: V4MessageLayout) -> some View {
        HStack(alignment: isFailed && isSelf ? .center : .bottom, spacing: V4BubbleMetrics.avatarGap) {
            if isSelf { Spacer(minLength: 0) }
            if layout.reservesAvatarSpace {
                if layout.showsAvatar {
                    V4ChatAvatarView(
                        subject: .user(id: message.senderID),
                        objectKey: senderMember?.avatarObjectKey,
                        avatarURL: senderMember?.avatarURL,
                        name: senderLabel,
                        colorSeed: message.senderID,
                        size: V4BubbleMetrics.avatarSize,
                        context: avatarContext
                    )
                    .senderTappable(onSenderTap, label: senderLabel)
                    .accessibilityIdentifier("message-avatar-\(message.id)")
                } else {
                    Color.clear.frame(width: V4BubbleMetrics.avatarSize, height: 1)
                }
            }
            // 重发键挂在气泡自身左外侧（在限宽框之前叠加）：紧贴气泡，且不占气泡的最大宽度。
            retainedWrapped(bubble(layout))
                .overlay(alignment: .leading) {
                    if isSelf, isFailed {
                        retryButton
                            .alignmentGuide(.leading) { $0[.trailing] + V4BubbleMetrics.avatarGap }
                    }
                }
                .frame(
                    maxWidth: V4BubbleMetrics.maxWidth(contentWidth: contentWidth),
                    alignment: isSelf ? .trailing : .leading
                )
            if !isSelf { Spacer(minLength: 0) }
        }
        .padding(.top, layout.isContinuation ? 0 : 6)
        .background(
            (isHighlighted ? theme.accent.accent.opacity(0.18) : Color.clear)
                .padding(.horizontal, -V4BubbleMetrics.listPadding)
                .padding(.vertical, -1)
        )
        .animation(V4Motion.eased(0.3), value: isHighlighted)
    }

    /// 发送失败：气泡外侧一个 28pt 红色重发键（原型 `.retry`）。
    private var retryButton: some View {
        Button {
            if !shouldSuppressTap() { onRetry?() }
        } label: {
            V4Icon("alert", size: .sm)
                .foregroundColor(.white)
                .frame(width: 28, height: 28)
                .background(Circle().fill(theme.colors.danger))
                .contentShape(Circle().inset(by: -8))
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.9))
        .accessibilityLabel(RedCodeL10n.string("chat_send_failed_retry"))
        .accessibilityIdentifier("resend-message-\(message.id)")
    }

    @ViewBuilder
    private func bubble(_ layout: V4MessageLayout) -> some View {
        switch layout.kind {
        case .media:
            mediaBubble(layout)
        case .poll(let id):
            pollBubble(layout, id: id)
        case .sticker:
            bubblelessMessage(layout) { stickerContent }
        case .bigEmoji(let emojis):
            bubblelessMessage(layout) { V4BigEmojiMessageGlyphs(emojis: emojis, sentAt: message.timestamp) }
        default:
            standardBubble(layout)
        }
    }

    // MARK: 文本 / 语音 / 文件 / 混排

    private func standardBubble(_ layout: V4MessageLayout) -> some View {
        let text = messageText
        let parts = attachmentParts
        return V4BubbleStack {
            if layout.showsSenderName {
                senderRow.v4BubbleStretch()
            }
            if let forwardText {
                V4ForwardHeader(text: forwardText, isOutgoing: isSelf)
            }
            if let quoted = message.quotedMessage {
                quote(quoted).v4BubbleStretch()
            }
            if parts.isEmpty, let preview = V4LinkPreviewContent.displayable(message, enabled: linkPreviewServices.displayEnabled) {
                // 链接预览卡片（011 FR-022）：正文 · 卡片 · 右下角时间。
                bodyText(text)
                    .fixedSize(horizontal: false, vertical: true)
                originalTextBlock
                translationBlock
                V4LinkPreviewCard(
                    content: preview,
                    isOutgoing: isSelf,
                    width: V4LinkPreviewMetrics.cardWidth(contentWidth: contentWidth)
                )
                .padding(.top, 6)
                HStack(spacing: 0) {
                    Spacer(minLength: 0)
                    meta(color: theme.bubbleMeta(outgoing: isSelf))
                }
                .padding(.top, 2)
                .v4BubbleStretch()
            } else if parts.isEmpty {
                textWithMeta(text)
                originalTextBlock
                translationBlock
            } else {
                if !text.isEmpty {
                    bodyText(text)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.bottom, translation == nil && message.originalText == nil ? 6 : 0)
                    originalTextBlock
                    translationBlock
                    if translation != nil || (isSelf && message.originalText != nil) { Color.clear.frame(height: 6) }
                }
                attachments(parts)
                HStack(spacing: 0) {
                    Spacer(minLength: 0)
                    meta(color: theme.bubbleMeta(outgoing: isSelf))
                }
                .padding(.top, 2)
                .v4BubbleStretch()
            }
            if !visibleReactions.isEmpty {
                V4ReactionRow(reactions: visibleReactions, onTap: onReactionTap)
            }
        }
        .padding(EdgeInsets(top: 6, leading: 10, bottom: 6, trailing: 10))
        .background(bubbleBackground(layout, drawsTail: true))
        .accessibilityIdentifier("message-bubble-\(message.id)")
    }

    private func bubbleBackground(_ layout: V4MessageLayout, drawsTail: Bool) -> some View {
        let shadow = theme.colors.bubbleShadow
        let shape = V4BubbleShape(isOutgoing: isSelf, hasTail: layout.hasTail, drawsTail: drawsTail)
        return shape
            .fill(theme.bubbleFill(outgoing: isSelf))
            .shadow(color: shadow.color, radius: shadow.blur / 2, x: shadow.offsetX, y: shadow.offsetY)
            // 会话内搜索的当前结果：气泡外 2pt 主色描边（原型 `.msg-row.hit-cur .bubble`）。
            .overlay(shape.stroke(isSearchCurrent ? theme.accent.accent : Color.clear, lineWidth: 2))
    }

    /// 发送者名（原型 `.sender`）：名字色按发送者稳定取色，右侧可带角色标签。
    private var senderRow: some View {
        HStack(spacing: 6) {
            Text(verbatim: senderLabel)
                .font(theme.font(.sm, weight: .semibold))
                .foregroundColor(theme.nameColor(V4Avatar.colorIndex(for: message.senderID)))
                .lineLimit(1)
                .senderTappable(onSenderTap, label: senderLabel)
            Spacer(minLength: 0)
            if let senderRoleLabel {
                Text(verbatim: senderRoleLabel)
                    .font(theme.font(11))
                    .foregroundColor(isSelf ? theme.bubbleSecondary(outgoing: true) : theme.colors.textTertiary)
                    .lineLimit(1)
            }
        }
        .padding(.bottom, 1)
    }

    private func quote(_ quoted: ChatMessageQuote) -> some View {
        let isOwn = !currentUserID.isEmpty && quoted.senderID == currentUserID
        let resolved = quoteSenderName?(quoted) ?? quoted.senderName
        let name: String
        if isOwn, !currentUserName.isEmpty {
            name = currentUserName
        } else {
            name = resolved.isEmpty ? RedCodeL10n.string("chat_quote") : resolved
        }
        return V4QuoteView(name: name, text: quoted.previewText, isOutgoing: isSelf)
    }

    // MARK: 正文

    /// 正文：群文本里的 @所有人 / @本人 强调 + 加粗；url / email / phone / card 片段着链接色并可点击
    /// （仅改显示，不改文本内容；识别规则见 `config/client/text-entities.json`）。
    private func styledText(_ text: String) -> Text {
        let mentions = (isGroup && message.messageType == .text) ? GroupMention.highlightRanges(in: text, selfKeys: currentUserMentionKeys) : []
        let entities = TextEntities.find(in: text)
        let memberMentions: [(range: Range<String.Index>, userID: String)] =
            (isGroup && message.messageType == .text && !message.mentionedUserIDs.isEmpty && onMentionTap != nil)
            ? MentionAll.scannedMentions(in: text).compactMap { scanned in
                mentionMemberResolver?(scanned.token).map { (range: scanned.range, userID: $0) }
            }
            : []
        let highlight = searchHighlight.flatMap { V4SearchHighlighter.ranges(of: $0, in: text).isEmpty ? nil : $0 }
        let fontSize = theme.fontScale.chatFontSize
        guard !mentions.isEmpty || !entities.isEmpty || highlight != nil || !memberMentions.isEmpty else {
            // 自绘基础表情内联成图（FR-013），其余字符原样。
            return V4InlineEmoji.text(text, fontSize: fontSize)
        }
        let segments = MessageBodySegmenter.segments(
            text: text, entities: entities, mentionRanges: mentions, memberMentions: memberMentions
        )
        var attributed = MessageBodySegmenter.attributed(
            segments,
            mentionFont: .system(size: theme.fontScale.chatFontSize, weight: .bold),
            mentionColor: theme.bubbleAccentText(outgoing: isSelf),
            linkColor: linkColor
        )
        // 会话内搜索命中（原型 `mark.hl`）：切片拼接后与原文逐字相同，可直接按原文区间换算。
        V4SearchHighlightStyle.apply(to: &attributed, source: text, query: highlight, isCurrent: isSearchCurrent, theme: theme)
        return V4InlineEmoji.text(attributed, source: text, fontSize: fontSize)
    }

    /// 对方气泡用链接色；己方气泡底色是主色系，链接用正文色 + 下划线保证对比度。
    private var linkColor: Color {
        isSelf ? theme.bubbleText(outgoing: true) : theme.accent.link
    }

    private func bodyText(_ text: String, reservingMeta: Bool = false) -> some View {
        let styled = styledText(text)
        let content = reservingMeta ? styled + metaReserve : styled
        return content
            .font(theme.chatFont)
            .foregroundColor(theme.bubbleText(outgoing: isSelf))
            .tint(linkColor)
            // 原型行高 1.38；系统字体自然行高约 1.2 倍。
            .lineSpacing((theme.fontScale.chatFontSize * 0.18).rounded())
            .messageEntityInteraction(onCopied: onEntityCopied, onMentionTap: onMentionTap)
    }

    /// 文字 + 浮在文末的时间：末行放得下时与文字同行，放不下换到下一行右侧（等价于原型 `.meta { float: right }`）。
    private func textWithMeta(_ text: String) -> some View {
        bodyText(text, reservingMeta: true)
            .fixedSize(horizontal: false, vertical: true)
            .v4BubbleFill()
            .overlay(alignment: .bottomTrailing) {
                meta(color: theme.bubbleMeta(outgoing: isSelf)).offset(y: 1)
            }
            .v4BubbleStretch()
    }

    private var deliveryIcon: MessageDeliveryIcon {
        MessageDeliveryIcon.resolve(isSelf: isSelf, isDeleted: message.isDeleted, status: message.status)
    }

    private var metaTime: String { ChatPresentation.messageTime(message.timestamp) }

    private var metaReserve: Text {
        let icon = deliveryIcon
        return V4BubbleMeta.reserveText(
            time: metaTime,
            isEdited: message.isEdited,
            isPinned: message.isPinned,
            hasTick: icon == .sending || icon == .delivered,
            theme: theme
        )
    }

    private func meta(color: Color) -> some View {
        V4BubbleMeta(
            time: metaTime,
            isEdited: message.isEdited,
            isPinned: message.isPinned,
            delivery: deliveryIcon,
            isRead: message.status == .read,
            color: color,
            onOpenReads: isGroup ? onOpenReads : nil,
            messageID: message.id
        )
    }

    /// 自己发出的消息：发送前翻译的原文显示在译文下方；别人的消息绝不显示。
    @ViewBuilder
    private var originalTextBlock: some View {
        if isSelf, !message.isDeleted, let original = message.originalText {
            V4OriginalTextBlock(text: original, isOutgoing: true, messageID: message.id)
                .v4BubbleStretch()
        }
    }

    @ViewBuilder
    private var translationBlock: some View {
        if let translation {
            V4TranslationBlock(
                item: translation,
                isOutgoing: isSelf,
                messageID: message.id,
                onToggle: { onToggleTranslation?() },
                onRetry: { onRetryTranslation?() }
            )
            .v4BubbleStretch()
        }
    }

    // MARK: 附件

    private func attachmentView(_ part: ChatMessagePart, style: AttachmentDisplayStyle) -> AttachmentContentView {
        AttachmentContentView(
            part: part,
            roomID: roomID,
            token: token,
            mediaAPI: mediaAPI,
            attachmentCache: attachmentCache,
            resolveAttachment: resolveAttachment,
            resolveThumbnail: resolveThumbnail,
            isSelf: isSelf,
            previewMessages: previewMessages,
            previewSenderName: senderLabel,
            previewSenderNameFor: messageSenderName,
            previewDate: message.timestamp,
            uploadProgress: uploadProgress,
            isUploadFailed: message.status == .failed,
            onCancelUpload: { onCancelUpload?() },
            onRetryUpload: { onRetry?() },
            style: style,
            autoDownloadChat: isGroup ? .group : .privateChat
        )
    }

    private func attachments(_ parts: [ChatMessagePart]) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            ForEach(parts, id: \.position) { part in
                attachmentView(part, style: .inline)
            }
        }
    }

    // MARK: 图片 / 相册

    /// 图片气泡（原型 `.bubble.media`）：无内边距、无尾巴；没有说明文字时时间压在图片右下角，
    /// 有说明时说明与时间在图片下方。多张图片按相册排版。
    private func mediaBubble(_ layout: V4MessageLayout) -> some View {
        let width = V4BubbleMetrics.mediaWidth(contentWidth: contentWidth)
        let parts = attachmentParts
        let caption = messageText
        let hasCaption = !caption.isEmpty || translation != nil
        let headInsets = EdgeInsets(top: 6, leading: 10, bottom: 2, trailing: 10)
        return VStack(alignment: .leading, spacing: 0) {
            if layout.showsSenderName {
                senderRow.padding(headInsets)
            }
            if let forwardText {
                V4ForwardHeader(text: forwardText, isOutgoing: isSelf).padding(headInsets)
            }
            if !hasCaption, let quoted = message.quotedMessage {
                quote(quoted).padding(.horizontal, 10)
            }
            visual(parts, width: width)
                .overlay(alignment: .bottomTrailing) {
                    if !hasCaption {
                        meta(color: .white)
                            .padding(.vertical, 3)
                            .padding(.horizontal, 6)
                            .background(Capsule().fill(Color.black.opacity(0.45)))
                            .padding(8)
                    }
                }
            if hasCaption {
                VStack(alignment: .leading, spacing: 0) {
                    if let quoted = message.quotedMessage {
                        quote(quoted)
                    }
                    if caption.isEmpty {
                        HStack(spacing: 0) {
                            Spacer(minLength: 0)
                            meta(color: theme.bubbleMeta(outgoing: isSelf))
                        }
                    } else {
                        bodyText(caption, reservingMeta: true)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .overlay(alignment: .bottomTrailing) {
                                meta(color: theme.bubbleMeta(outgoing: isSelf)).offset(y: 1)
                            }
                    }
                    originalTextBlock
                    if let translation {
                        V4TranslationBlock(
                            item: translation,
                            isOutgoing: isSelf,
                            messageID: message.id,
                            onToggle: { onToggleTranslation?() },
                            onRetry: { onRetryTranslation?() }
                        )
                    }
                }
                .padding(EdgeInsets(top: 6, leading: 10, bottom: 10, trailing: 10))
            }
            if !visibleReactions.isEmpty {
                V4ReactionRow(reactions: visibleReactions, onTap: onReactionTap)
                    .padding(EdgeInsets(top: 0, leading: 10, bottom: 8, trailing: 10))
            }
        }
        .frame(width: width, alignment: .leading)
        .background(theme.bubbleFill(outgoing: isSelf))
        .clipShape(V4BubbleShape(isOutgoing: isSelf, hasTail: layout.hasTail, drawsTail: false))
        .shadow(
            color: theme.colors.bubbleShadow.color,
            radius: theme.colors.bubbleShadow.blur / 2,
            x: theme.colors.bubbleShadow.offsetX,
            y: theme.colors.bubbleShadow.offsetY
        )
        .accessibilityIdentifier("message-bubble-\(message.id)")
    }

    @ViewBuilder
    private func visual(_ parts: [ChatMessagePart], width: CGFloat) -> some View {
        if parts.count == 1, let part = parts.first {
            attachmentView(part, style: .cover(width: width))
        } else {
            let album = V4AlbumLayout(count: parts.count, width: width)
            ZStack(alignment: .topLeading) {
                ForEach(Array(parts.enumerated()), id: \.element.position) { index, part in
                    let frame = album.frames[index]
                    attachmentView(part, style: .tile(frame.size))
                        .offset(x: frame.minX, y: frame.minY)
                }
            }
            .frame(width: album.size.width, height: album.size.height, alignment: .topLeading)
        }
    }

    // MARK: 贴纸 / 大表情（无气泡）

    /// 贴纸与大表情（原型 `.sticker-msg` / `.big-emoji`）：不画气泡；群聊发送者名与转发来源是半透明胶囊，
    /// 时间与送达状态在下方胶囊里，表情回应跟在最下面。
    private func bubblelessMessage<Content: View>(_ layout: V4MessageLayout, @ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: isSelf ? .trailing : .leading, spacing: 2) {
            if layout.showsSenderName {
                pill {
                    Text(verbatim: senderLabel)
                        .font(theme.font(.sm, weight: .semibold))
                        .lineLimit(1)
                }
                .senderTappable(onSenderTap, label: senderLabel)
            }
            if let forwardText {
                pill {
                    HStack(spacing: 4) {
                        V4Icon("forward", size: .xs)
                        Text(verbatim: forwardText).font(theme.font(.xs)).lineLimit(1)
                    }
                }
            }
            content()
            pill {
                V4BubbleMeta(
                    time: metaTime,
                    isEdited: message.isEdited,
                    isPinned: message.isPinned,
                    delivery: deliveryIcon,
                    isRead: message.status == .read,
                    color: .white,
                    onOpenReads: isGroup ? onOpenReads : nil,
                    messageID: message.id
                )
            }
            if !visibleReactions.isEmpty {
                V4ReactionRow(reactions: visibleReactions, onTap: onReactionTap)
            }
        }
        .overlay {
            if isSearchCurrent {
                RoundedRectangle(cornerRadius: 12, style: .continuous).stroke(theme.accent.accent, lineWidth: 2).padding(-4)
            }
        }
        .accessibilityIdentifier("message-bubble-\(message.id)")
    }

    private func pill<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        content()
            .foregroundColor(.white)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(Capsule().fill(theme.colors.systemPill))
    }

    /// 贴纸图：150pt 方框内等比缩放（附件加载、预览、上传进度沿用附件视图）。
    @ViewBuilder
    private var stickerContent: some View {
        if let part = attachmentParts.first {
            attachmentView(part, style: .sticker(V4BubbleMetrics.stickerSize))
                .accessibilityIdentifier("message-sticker-\(message.id)")
        }
    }

    // MARK: 投票

    private func pollBubble(_ layout: V4MessageLayout, id: String) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            if layout.showsSenderName { senderRow }
            if let pollController {
                V4PollCard(controller: pollController, id: id, isOutgoing: isSelf) {
                    meta(color: theme.bubbleMeta(outgoing: isSelf))
                }
            }
            if !visibleReactions.isEmpty {
                V4ReactionRow(reactions: visibleReactions, onTap: onReactionTap)
            }
        }
        .padding(EdgeInsets(top: 6, leading: 10, bottom: 6, trailing: 10))
        .frame(width: V4BubbleMetrics.mediaWidth(contentWidth: contentWidth), alignment: .leading)
        .background(bubbleBackground(layout, drawsTail: true))
        .accessibilityIdentifier("message-bubble-\(message.id)")
    }

    /// 仅由服务端占位摘要 token 组成（以空白分隔）时为 true。
    static func isPlaceholderSummary(_ text: String) -> Bool {
        V4MessageText.isPlaceholderSummary(text)
    }
}

private struct V4SenderTappableModifier: ViewModifier {
    let action: () -> Void
    let label: String
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    func body(content: Content) -> some View {
        content
            .contentShape(Rectangle())
            .onTapGesture {
                guard !shouldSuppressTap() else { return }
                action()
            }
            .accessibilityAddTraits(.isButton)
            .accessibilityLabel(label)
    }
}

private extension View {
    /// 发送者头像/名称：有点击动作时才加点击手势与按钮语义，否则原样返回（不吞掉气泡的其它手势）。
    @ViewBuilder
    func senderTappable(_ action: (() -> Void)?, label: String) -> some View {
        if let action {
            modifier(V4SenderTappableModifier(action: action, label: label))
        } else {
            self
        }
    }

    /// 在支持收紧排版的系统上铺满气泡宽度（配合 `v4BubbleStretch()`）；iOS 15 保持自身宽度，避免把气泡撑满。
    @ViewBuilder
    func v4BubbleFill() -> some View {
        if #available(iOS 16.0, macOS 13.0, *) {
            frame(maxWidth: .infinity, alignment: .leading)
        } else {
            self
        }
    }
}
