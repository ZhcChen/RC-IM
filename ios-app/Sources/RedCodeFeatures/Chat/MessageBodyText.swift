import Foundation
import SwiftUI
#if os(iOS)
import SafariServices
import UIKit
#endif

/// 正文切片：拼接后与原文逐字相同；`link` 非空时是可点击片段，`isMention` 为 @所有人 记号。
/// `mentionUserID` 非空时是能对应到群成员的 `@名字`（024），点击打开该成员资料。
struct MessageBodySegment: Equatable {
    var text: String
    var link: URL?
    var isMention: Bool
    var mentionUserID: String? = nil
}

/// 024：`@名字` 可点击片段的自定义链接 `redcode-mention://member?id=<userID>`，由 `MessageEntityInteraction` 拦截处理。
enum MentionLink {
    static let scheme = "redcode-mention"

    static func url(userID: String) -> URL? {
        var components = URLComponents()
        components.scheme = scheme
        components.host = "member"
        components.queryItems = [URLQueryItem(name: "id", value: userID)]
        return components.url
    }

    static func parse(_ url: URL) -> String? {
        guard url.scheme?.lowercased() == scheme,
              let components = URLComponents(url: url, resolvingAgainstBaseURL: false),
              let id = components.queryItems?.first(where: { $0.name == "id" })?.value, !id.isEmpty else { return nil }
        return id
    }
}

/// 把正文按「可点击片段 + @所有人 记号」切片（纯函数，便于单测）。
enum MessageBodySegmenter {
    static func segments(
        text: String,
        entities: [TextEntity],
        mentionRanges: [Range<String.Index>],
        memberMentions: [(range: Range<String.Index>, userID: String)] = []
    ) -> [MessageBodySegment] {
        guard !text.isEmpty else { return [] }
        let entityRanges: [(Range<String.Index>, URL)] = entities.compactMap { entity in
            guard let range = Range(entity.range, in: text), let url = entity.linkURL else { return nil }
            return (range, url)
        }
        var bounds: Set<String.Index> = [text.startIndex, text.endIndex]
        for (range, _) in entityRanges { bounds.insert(range.lowerBound); bounds.insert(range.upperBound) }
        for range in mentionRanges { bounds.insert(range.lowerBound); bounds.insert(range.upperBound) }
        for member in memberMentions { bounds.insert(member.range.lowerBound); bounds.insert(member.range.upperBound) }
        let sorted = bounds.sorted()
        var result: [MessageBodySegment] = []
        for (lower, upper) in zip(sorted, sorted.dropFirst()) where lower < upper {
            let link = entityRanges.first { $0.0.lowerBound <= lower && upper <= $0.0.upperBound }?.1
            let isMention = mentionRanges.contains { $0.lowerBound <= lower && upper <= $0.upperBound }
            // 网址 / 邮箱等实体优先：@ 片段落在实体里时不再当成员 @。
            let memberID = link == nil
                ? memberMentions.first { $0.range.lowerBound <= lower && upper <= $0.range.upperBound }?.userID
                : nil
            let piece = String(text[lower..<upper])
            if var last = result.last, last.link == link, last.isMention == isMention, last.mentionUserID == memberID {
                last.text += piece
                result[result.count - 1] = last
            } else {
                result.append(MessageBodySegment(text: piece, link: link, isMention: isMention, mentionUserID: memberID))
            }
        }
        return result
    }

    static func attributed(
        _ segments: [MessageBodySegment],
        mentionFont: Font,
        mentionColor: Color,
        linkColor: Color
    ) -> AttributedString {
        segments.reduce(into: AttributedString()) { partial, segment in
            var piece = AttributedString(segment.text)
            if segment.isMention || segment.mentionUserID != nil {
                piece.font = mentionFont
                piece.foregroundColor = mentionColor
                piece.underlineStyle = segment.isMention ? .single : nil
            }
            if let userID = segment.mentionUserID, let url = MentionLink.url(userID: userID) {
                piece.link = url
            }
            if let link = segment.link {
                piece.link = link
                piece.foregroundColor = linkColor
                piece.underlineStyle = .single
            }
            partial.append(piece)
        }
    }
}

/// 点击正文片段：http/https 应用内打开（SFSafariViewController）；email / phone / card 弹出操作面板。
/// 用 `OpenURLAction` 拦截，所有点击都返回 `.handled`，不会交给系统，也不会触发气泡的其它手势。
struct MessageEntityInteraction: ViewModifier {
    var onCopied: (() -> Void)?
    /// 点击能对应到群成员的 `@名字`（024）：参数是成员用户 ID。
    var onMentionTap: ((String) -> Void)?

    @State private var pending: PendingEntity?
    /// 官方站点的群邀请链接（`www.imchatly.com` / `a.imchatly.com` 的 `/g/<code>`）在应用内打开加群页（011 FR-027）；没有注入时按普通网址处理。
    @Environment(\.v4InviteLinkOpener) private var inviteLinkOpener
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    struct PendingEntity: Identifiable {
        let kind: TextEntity.Kind
        let value: String
        var id: String { "\(kind.rawValue):\(value)" }
    }

    func body(content: Content) -> some View {
        content
            .environment(\.openURL, OpenURLAction { url in
                guard !shouldSuppressTap() else { return .handled }
                if let userID = MentionLink.parse(url) {
                    onMentionTap?(userID)
                } else if let parsed = TextEntityLink.parse(url) {
                    pending = PendingEntity(kind: parsed.kind, value: parsed.value)
                } else if let scheme = url.scheme?.lowercased(), scheme == "http" || scheme == "https" {
                    if let inviteLinkOpener, let code = V4InviteLinkCode.code(fromRecognizedLink: url.absoluteString) {
                        inviteLinkOpener(code)
                    } else {
                        MessageEntityOpener.openInApp(url)
                    }
                }
                return .handled
            })
            .confirmationDialog(
                pending?.value ?? "",
                isPresented: Binding(get: { pending != nil }, set: { if !$0 { pending = nil } }),
                titleVisibility: .visible,
                presenting: pending
            ) { entity in
                Button(RedCodeL10n.string("chat_copy")) {
                    MessageEntityOpener.copy(entity.value)
                    onCopied?()
                }
                switch entity.kind {
                case .email:
                    Button(RedCodeL10n.string("chat_entity_send_email")) {
                        MessageEntityOpener.openExternal("mailto:\(entity.value)")
                    }
                case .phone:
                    Button(RedCodeL10n.string("chat_entity_call")) {
                        MessageEntityOpener.openExternal("tel:\(TextEntityLink.dialable(entity.value))")
                    }
                case .card, .url:
                    EmptyView()
                }
                Button(RedCodeL10n.string("chat_cancel"), role: .cancel) {}
            }
    }
}

@MainActor
enum MessageEntityOpener {
    static func copy(_ value: String) {
        #if canImport(UIKit)
        UIPasteboard.general.string = value
        #elseif canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(value, forType: .string)
        #endif
    }

    /// mailto: / tel: 交给系统（不申请电话权限，系统会自行确认拨号）。
    static func openExternal(_ raw: String) {
        #if os(iOS)
        guard let url = URL(string: raw) else { return }
        UIApplication.shared.open(url)
        #endif
    }

    /// 应用内打开网页：在最上层控制器上弹出 SFSafariViewController。
    static func openInApp(_ url: URL) {
        #if os(iOS)
        guard let presenter = topViewController() else {
            UIApplication.shared.open(url)
            return
        }
        let safari = SFSafariViewController(url: url)
        safari.dismissButtonStyle = .close
        presenter.present(safari, animated: true)
        #endif
    }

    #if os(iOS)
    private static func topViewController() -> UIViewController? {
        let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
        let scene = scenes.first { $0.activationState == .foregroundActive } ?? scenes.first
        let window = scene?.windows.first { $0.isKeyWindow } ?? scene?.windows.first
        var top = window?.rootViewController
        while let presented = top?.presentedViewController, !presented.isBeingDismissed {
            top = presented
        }
        return top
    }
    #endif
}

extension View {
    func messageEntityInteraction(onCopied: (() -> Void)? = nil, onMentionTap: ((String) -> Void)? = nil) -> some View {
        modifier(MessageEntityInteraction(onCopied: onCopied, onMentionTap: onMentionTap))
    }
}
