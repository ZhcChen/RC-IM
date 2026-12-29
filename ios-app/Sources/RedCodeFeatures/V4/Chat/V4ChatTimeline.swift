import Foundation
import RedCodeNetworking

// v4 聊天页的纯逻辑（011 T027）：气泡类型选择、时间线分组（连续消息合并、发送者名与头像、尾巴）、
// 未读分隔线位置、转发来源显示名、顶栏副标题。不依赖 SwiftUI，全部可单测
// （Tests/RedCodeFeaturesTests/V4ChatTimelineTests.swift）。

/// 一条消息用哪种气泡画（原型 `ChatlyRender.messageList` 的分支）。
public enum V4BubbleKind: Equatable, Sendable {
    /// 系统消息：居中胶囊，无头像与气泡。
    case system
    /// 撤回提示：居中胶囊（`byAdmin` 为群主 / 管理员撤回他人消息）。
    case recalled(byAdmin: Bool)
    /// 投票卡片。
    case poll(id: String)
    /// 纯文字（含不带附件的类型占位）。
    case text
    /// 只有图片 / 视频：1 张为单图，多张为相册；正文作为说明显示在图片下方。
    case media(count: Int)
    /// 单条语音，无文字。
    case voice
    /// 只有文件，无文字。
    case file
    /// 文字 + 附件，或多种附件混排。
    case mixed
    /// 当前版本不认识且没有可显示的文字：占位气泡（FR-050）。
    case unsupported
    /// 贴纸（image 部件带 `extra.sticker`，011 FR-020）：无气泡大图，下方时间胶囊。
    case sticker
    /// 只由 1～3 个自绘基础表情组成的文字（011 FR-013）：无气泡、放大，按偏好播放动效。
    case bigEmoji([String])

    /// 居中提示类（不参与连续消息合并，没有头像与尾巴）。
    public var isNotice: Bool {
        switch self {
        case .system, .recalled: true
        default: false
        }
    }

    /// 图片气泡：无内边距、无尾巴，时间压在图片上。
    public var isMedia: Bool {
        if case .media = self { return true }
        return false
    }

    /// 无气泡显示（贴纸、大表情）：没有气泡底色与尾巴，时间放在下方胶囊里。
    public var isBubbleless: Bool {
        switch self {
        case .sticker, .bigEmoji: true
        default: false
        }
    }

    public static func resolve(_ message: ChatMessage, pollsAvailable: Bool = true) -> V4BubbleKind {
        if message.isDeleted { return .recalled(byAdmin: message.recalledByAdmin) }
        if message.messageType == .system, message.attachments.isEmpty { return .system }
        if let pollID = message.pollID, pollsAvailable { return .poll(id: pollID) }

        let parts = message.parts.filter { $0.attachment != nil && $0.isSupported }
        let text = V4MessageText.visibleText(message)
        if parts.count == 1, parts[0].partType == .image, message.stickerRef != nil { return .sticker }
        if parts.isEmpty {
            if text.isEmpty, message.unsupportedPlaceholderIfNeeded != nil { return .unsupported }
            // 引用回复与带链接预览的消息保留气泡（原型：`kind === "text" && !q`）。
            if message.quotedMessage == nil, message.linkPreview == nil,
               message.messageType == .text || message.messageType == .mixed,
               let emojis = V4EmojiCatalog.emojiOnly(text) {
                return .bigEmoji(emojis)
            }
            return .text
        }
        // 类型未知但带可识别附件：附件照常显示，另补占位文字（按图文混排画）。
        if text.isEmpty, message.unsupportedPlaceholderIfNeeded != nil { return .mixed }
        let visual = parts.filter { $0.partType == .image || $0.partType == .video }
        if visual.count == parts.count { return .media(count: parts.count) }
        guard text.isEmpty else { return .mixed }
        if parts.count == 1, parts[0].partType == .audio { return .voice }
        if parts.allSatisfy({ $0.partType != .audio && $0.partType != .image && $0.partType != .video }) { return .file }
        return .mixed
    }
}

/// 气泡正文。
public enum V4MessageText {
    /// 用户可见的正文：去掉首尾空白；带附件时服务端生成的占位摘要（“[图片]”等）不是用户输入，不显示。
    public static func visibleText(_ message: ChatMessage) -> String {
        let trimmed = message.content.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, !message.attachments.isEmpty else { return trimmed }
        if isPlaceholderSummary(trimmed) { return "" }
        // 图文同发时服务端摘要是“文字 + 占位 token”（如“你好 [图片]”）：有文字部件就以文字部件为准；
        // 没有部件信息（本地缓存/E2EE 回填）时只去掉首尾的占位 token，保留用户文字中间自己输入的方括号。
        let textParts = message.parts.filter { $0.partType == .text }.compactMap { $0.text?.trimmingCharacters(in: .whitespacesAndNewlines) }.filter { !$0.isEmpty }
        if !textParts.isEmpty { return textParts.joined(separator: " ") }
        return strippingEdgePlaceholders(trimmed)
    }

    /// 去掉首尾连续的占位 token（以空白分隔），中间内容原样保留。
    static func strippingEdgePlaceholders(_ text: String) -> String {
        var tokens = text.split(whereSeparator: { $0.isWhitespace }).map(String.init)
        while let first = tokens.first, RedCodeUserText.placeholderTokens.contains(first) { tokens.removeFirst() }
        while let last = tokens.last, RedCodeUserText.placeholderTokens.contains(last) { tokens.removeLast() }
        return tokens.isEmpty ? text : tokens.joined(separator: " ")
    }

    /// 气泡里实际显示的文字：正文；没有正文时按类型给占位（不认识的类型用统一占位，避免空白气泡）。
    public static func displayText(_ message: ChatMessage) -> String {
        let text = visibleText(message)
        if !text.isEmpty { return text }
        if let unsupported = message.unsupportedPlaceholderIfNeeded { return unsupported }
        if !message.attachments.isEmpty { return "" }
        switch message.messageType {
        case .image: return "[\(RedCodeL10n.string("chat_type_image"))]"
        case .audio: return "[\(RedCodeL10n.string("chat_type_audio"))]"
        case .video: return "[\(RedCodeL10n.string("chat_type_video"))]"
        case .file: return "[\(RedCodeL10n.string("chat_type_file"))]"
        case .mixed, .system: return "[\(RedCodeL10n.string("chat_type_message"))]"
        case .text: return ""
        case .unknown: return UnsupportedMessageText.placeholder
        }
    }

    /// 仅由服务端占位摘要 token 组成（以空白分隔）时为 true。
    public static func isPlaceholderSummary(_ text: String) -> Bool {
        let tokens = text.split(whereSeparator: { $0.isWhitespace }).map(String.init)
        return !tokens.isEmpty && tokens.allSatisfy { RedCodeUserText.placeholderTokens.contains($0) }
    }
}

/// 一条消息在时间线里的排版信息（原型 `showName` / `showAvatar` / `tail` / `cont`）。
public struct V4MessageLayout: Equatable, Sendable {
    public let kind: V4BubbleKind
    public let isOutgoing: Bool
    /// 与上一条是同一发送者的连续消息：行间距收紧，不重复发送者名。
    public let isContinuation: Bool
    /// 群聊他人消息、一组里的第一条：气泡顶部显示发送者名。
    public let showsSenderName: Bool
    /// 群聊他人消息、一组里的最后一条：左侧显示头像；组内其余消息留出同宽空位。
    public let showsAvatar: Bool
    /// 群聊他人消息都要给头像留位（不管这一条画不画头像）。
    public let reservesAvatarSpace: Bool
    /// 一组里的最后一条带尾巴。
    public let hasTail: Bool

    public init(
        kind: V4BubbleKind,
        isOutgoing: Bool,
        isContinuation: Bool = false,
        showsSenderName: Bool = false,
        showsAvatar: Bool = false,
        reservesAvatarSpace: Bool = false,
        hasTail: Bool = true
    ) {
        self.kind = kind
        self.isOutgoing = isOutgoing
        self.isContinuation = isContinuation
        self.showsSenderName = showsSenderName
        self.showsAvatar = showsAvatar
        self.reservesAvatarSpace = reservesAvatarSpace
        self.hasTail = hasTail
    }
}

/// 时间线条目：日期分隔、未读分隔线、消息。
public enum V4TimelineItem: Equatable, Identifiable {
    case day(key: String, label: String)
    case unreadSeparator
    case message(ChatMessage, V4MessageLayout)

    public static let unreadSeparatorID = "v4-unread-separator"

    public var id: String {
        switch self {
        case .day(let key, _): "day-\(key)"
        case .unreadSeparator: Self.unreadSeparatorID
        case .message(let message, _): message.id
        }
    }
}

public enum V4ChatTimeline {
    /// 组装时间线：按自然日插日期分隔，在 `unreadAnchorID` 之前插未读分隔线，并计算每条消息的合并排版。
    /// 输入需已按时间升序。同一发送者的连续气泡合并成一组；日期分隔、未读分隔线、系统 / 撤回提示会断开分组。
    public static func build(
        messages: [ChatMessage],
        currentUserID: String,
        isGroup: Bool,
        unreadAnchorID: String? = nil,
        pollsAvailable: Bool = true,
        calendar: Calendar = .current,
        dayLabel: (Date) -> String
    ) -> [V4TimelineItem] {
        struct Entry {
            let message: ChatMessage
            let kind: V4BubbleKind
            let dayKey: String
            /// 这条消息前面有分隔（日期或未读线），不能与上一条合并。
            let breaksBefore: Bool
        }

        var entries: [Entry] = []
        entries.reserveCapacity(messages.count)
        var lastDayKey: String?
        for message in messages {
            let components = calendar.dateComponents([.year, .month, .day], from: message.timestamp)
            let dayKey = "\(components.year ?? 0)-\(components.month ?? 0)-\(components.day ?? 0)"
            let newDay = dayKey != lastDayKey
            lastDayKey = dayKey
            entries.append(Entry(
                message: message,
                kind: V4BubbleKind.resolve(message, pollsAvailable: pollsAvailable),
                dayKey: dayKey,
                breaksBefore: newDay || message.id == unreadAnchorID
            ))
        }

        var items: [V4TimelineItem] = []
        items.reserveCapacity(entries.count + 8)
        var emittedDay: String?
        for (index, entry) in entries.enumerated() {
            if entry.dayKey != emittedDay {
                items.append(.day(key: entry.dayKey, label: dayLabel(entry.message.timestamp)))
                emittedDay = entry.dayKey
            }
            if entry.message.id == unreadAnchorID {
                items.append(.unreadSeparator)
            }
            let isOutgoing = !currentUserID.isEmpty && entry.message.senderID == currentUserID
            if entry.kind.isNotice {
                items.append(.message(entry.message, V4MessageLayout(kind: entry.kind, isOutgoing: isOutgoing, hasTail: false)))
                continue
            }
            let previous = index > 0 ? entries[index - 1] : nil
            let next = index + 1 < entries.count ? entries[index + 1] : nil
            let samePrevious = previous.map {
                !entry.breaksBefore && !$0.kind.isNotice && $0.message.senderID == entry.message.senderID
            } ?? false
            let sameNext = next.map {
                !$0.breaksBefore && !$0.kind.isNotice && $0.message.senderID == entry.message.senderID
            } ?? false
            let groupIncoming = isGroup && !isOutgoing
            items.append(.message(entry.message, V4MessageLayout(
                kind: entry.kind,
                isOutgoing: isOutgoing,
                isContinuation: samePrevious,
                showsSenderName: groupIncoming && !samePrevious,
                showsAvatar: groupIncoming && !sameNext,
                reservesAvatarSpace: groupIncoming,
                hasTail: !sameNext
            )))
        }
        return items
    }

    /// 未读分隔线画在哪条消息之前（进入会话时算一次，015 FR-020：锚点按服务端水位）。
    ///
    /// - 没有未读返回 nil；
    /// - 已读位置（`lastReadMessageID`）在已加载的消息里：取它之后第一条他人发的非系统消息；
    /// - 否则有水位时间（`lastReadAt`）且已加载范围覆盖到水位：取水位之后第一条；
    /// - 水位未知或不在已加载范围：按未读数从末尾往前数他人消息；已加载的他人消息不足未读数时取最早的一条。
    public static func unreadAnchorID(
        messages: [ChatMessage],
        lastReadMessageID: String?,
        lastReadAt: Date? = nil,
        unreadCount: Int,
        currentUserID: String
    ) -> String? {
        guard unreadCount > 0, !messages.isEmpty else { return nil }
        if let lastReadMessageID, let index = messages.firstIndex(where: { $0.id == lastReadMessageID }) {
            return messages[(index + 1)...].first { countsAsUnread($0, currentUserID: currentUserID) }?.id
        }
        if let lastReadAt, let earliest = messages.first?.timestamp, earliest <= lastReadAt,
           let anchor = messages.first(where: { $0.timestamp > lastReadAt && countsAsUnread($0, currentUserID: currentUserID) }) {
            return anchor.id
        }
        return countedFromEnd(messages: messages, unreadCount: unreadCount, currentUserID: currentUserID)
    }

    /// 首屏最终定位之前的预计落点（见 `provisionalLanding`）。
    public struct ProvisionalLanding: Equatable {
        /// 预计的未读分隔线位置（画在这条消息之前）；还判断不了时为 nil。
        public let unreadAnchorID: String?
        /// 已在已加载消息里的未读 @ 目标；没有或还没加载到时为 nil。
        public let mentionID: String?

        public init(unreadAnchorID: String?, mentionID: String?) {
            self.unreadAnchorID = unreadAnchorID
            self.mentionID = mentionID
        }
    }

    /// 进入有未读的会话时，最终定位（`unreadAnchorID`，要等控制器把消息追平）之前先把视口放到哪里。
    ///
    /// 不先放的话，这段时间列表停在已加载消息的最上面，定位完成后整屏跳一次（真机录像可见）。
    /// 只用可靠的依据：已读位置在已加载消息里、或已加载范围覆盖到已读水位时，取其后第一条未读；
    /// 不按未读数从末尾倒数——只有本机缓存、最新一页还没到时，末尾的消息都是已读的。
    /// 判断不出落点时返回 nil（保持现状，等最终定位）。
    public static func provisionalLanding(
        messages: [ChatMessage],
        mentionTargetID: String?,
        lastReadMessageID: String?,
        lastReadAt: Date? = nil,
        unreadCount: Int,
        currentUserID: String
    ) -> ProvisionalLanding? {
        guard !messages.isEmpty else { return nil }
        let mentionID = mentionTargetID.flatMap { target in
            messages.contains { $0.id == target && !$0.isDeleted } ? target : nil
        }
        var anchorID: String?
        if unreadCount > 0 {
            if let lastReadMessageID, let index = messages.firstIndex(where: { $0.id == lastReadMessageID }) {
                anchorID = messages[(index + 1)...].first { countsAsUnread($0, currentUserID: currentUserID) }?.id
            } else if let lastReadAt, let earliest = messages.first?.timestamp, earliest <= lastReadAt {
                anchorID = messages.first { $0.timestamp > lastReadAt && countsAsUnread($0, currentUserID: currentUserID) }?.id
            }
        }
        guard anchorID != nil || mentionID != nil else { return nil }
        return ProvisionalLanding(unreadAnchorID: anchorID, mentionID: mentionID)
    }

    /// “回到底部”按钮第一次点击的目标（015 FR-023）：会话还有未读时，已读水位之后第一条未读；
    /// 水位未知时按未读数从末尾往前数。没有未读返回 nil（直接回到底部）。
    public static func firstUnreadID(
        messages: [ChatMessage],
        readUntil: Date?,
        readUntilID: String? = nil,
        unreadCount: Int,
        currentUserID: String
    ) -> String? {
        guard unreadCount > 0, !messages.isEmpty else { return nil }
        if let readUntil {
            let floor = (readUntil, readUntilID ?? "~")
            if let first = messages.first(where: {
                ($0.timestamp, $0.id) > floor && countsAsUnread($0, currentUserID: currentUserID)
            }) {
                return first.id
            }
        }
        return countedFromEnd(messages: messages, unreadCount: unreadCount, currentUserID: currentUserID)
    }

    static func countsAsUnread(_ message: ChatMessage, currentUserID: String) -> Bool {
        message.senderID != currentUserID && message.messageType != .system && !message.isDeleted
    }

    private static func countedFromEnd(messages: [ChatMessage], unreadCount: Int, currentUserID: String) -> String? {
        let incoming = messages.filter { countsAsUnread($0, currentUserID: currentUserID) }
        guard !incoming.isEmpty else { return nil }
        return incoming[max(incoming.count - unreadCount, 0)].id
    }
}

/// 转发来源的显示名（气泡顶部“转发自 X”）。
public enum V4ForwardLabel {
    /// 好友备注 > 昵称 > 账号；开启「群成员资料仅群主/管理员可见」时不回落账号。都没有时返回 nil（只显示“转发的消息”）。
    public static func name(
        for source: ChatMessageForwardSource,
        remarks: [String: String],
        profileAdminOnly: Bool
    ) -> String? {
        if let remark = remarks[source.senderID]?.trimmingCharacters(in: .whitespacesAndNewlines), !remark.isEmpty {
            return remark
        }
        if let nickname = source.senderNickname, !nickname.isEmpty { return nickname }
        guard !profileAdminOnly, let username = source.senderUsername, !username.isEmpty else { return nil }
        return username
    }

    public static func text(
        for source: ChatMessageForwardSource,
        remarks: [String: String],
        profileAdminOnly: Bool
    ) -> String {
        guard let name = name(for: source, remarks: remarks, profileAdminOnly: profileAdminOnly) else {
            return RedCodeL10n.string("v4_chat_forwarded")
        }
        return RedCodeL10n.format("v4_chat_forwarded_from", name)
    }
}

/// 群聊顶栏副标题。
public enum V4ChatSubtitle {
    /// 群成员数：只对群主 / 管理员显示（v3 的隐私规则：普通成员不显示成员数量）；成员列表不可见或为空时不显示。
    /// 群内在线人数没有数据来源，不显示。
    public static func groupMemberCount(policy: GroupPolicy?, memberCount: Int) -> String? {
        guard let policy, memberCount > 0 else { return nil }
        let role = policy.memberRole?.lowercased()
        let isManager = policy.ownerID == policy.currentUserID
            || policy.adminIDs.contains(policy.currentUserID)
            || role == "owner" || role == "admin"
        guard isManager else { return nil }
        return RedCodeL10n.format("group_member_count", memberCount)
    }
}

/// 语音条的波形（服务端不下发波形数据）：按附件 key 生成稳定的伪随机柱高，同一条语音每次画出来都一样。
public enum V4VoiceWaveform {
    public static let barCount = 34

    /// 34 根柱子的高度（4...22pt），算法同原型 `waveform(seed)`。
    public static func bars(seed: String) -> [Double] {
        var state = seed.unicodeScalars.reduce(7) { ($0 &* 31 &+ Int($1.value)) % 233_280 }
        if state <= 0 { state = 7 }
        return (0..<barCount).map { _ in
            state = (state * 9_301 + 49_297) % 233_280
            return 4 + (Double(state) / 233_280 * 18).rounded()
        }
    }
}
