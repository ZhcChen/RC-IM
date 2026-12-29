import Foundation
import SwiftUI
import RedCodeNetworking

/// 服务端 `group_invitation` 实时事件（被邀请人在线时收到）。
public struct GroupInvitationEvent: Equatable, Sendable {
    public let invitationID: String
    public let roomID: String
    public let roomName: String?
    public let inviterID: String?
    public let inviterName: String?

    public init(invitationID: String, roomID: String, roomName: String?, inviterID: String?, inviterName: String?) {
        self.invitationID = invitationID
        self.roomID = roomID
        self.roomName = roomName
        self.inviterID = inviterID
        self.inviterName = inviterName
    }

    /// 缺少 `invitation_id` 时无法去重，也无法定位邀请，按无效事件忽略。
    public init?(event: WebSocketServerEvent) {
        guard event.type == "group_invitation",
              let invitationID = event.stringValue(for: "invitation_id")?.trimmingCharacters(in: .whitespacesAndNewlines),
              !invitationID.isEmpty else {
            return nil
        }
        func clean(_ key: String) -> String? {
            let value = event.stringValue(for: key)?.trimmingCharacters(in: .whitespacesAndNewlines)
            return (value?.isEmpty ?? true) ? nil : value
        }
        self.init(
            invitationID: invitationID,
            roomID: clean("room_id") ?? "",
            roomName: clean("room_name"),
            inviterID: clean("inviter_id"),
            inviterName: clean("inviter_name")
        )
    }

    /// 前台提醒文案：`{inviter} te invitó al grupo {room}`（8 种语言），邀请人缺失时用不带邀请人的版本。
    public var bannerText: String {
        let room = roomName ?? RedCodeL10n.string("group_chats")
        if let inviterName {
            return RedCodeL10n.format("group_invitation_notify_body", inviterName, room)
        }
        return RedCodeL10n.format("group_invitation_notify_body_no_inviter", room)
    }
}

public struct GroupInvitationBannerItem: Equatable, Identifiable, Sendable {
    public let id: String
    public let title: String
    public let text: String
}

/// 群邀请实时通知：刷新联系人角标、通知已打开的邀请页重新加载，并给前台提醒（同一 `invitation_id` 只提醒一次）。
@MainActor
public final class GroupInvitationNotifier: ObservableObject {
    /// 收到邀请事件后广播，已打开的群目录/群邀请页据此重新拉取列表。
    public static let didReceiveInvitation = Notification.Name("redcode.group-invitation.received")

    @Published public private(set) var banner: GroupInvitationBannerItem?

    private let contactsController: ContactsController
    private let tokenProvider: @MainActor () -> String?
    private var alertedInvitationIDs: [String] = []
    private static let alertedLimit = 200

    public init(contactsController: ContactsController, tokenProvider: @escaping @MainActor () -> String?) {
        self.contactsController = contactsController
        self.tokenProvider = tokenProvider
    }

    /// 非 `group_invitation` 或字段无效的事件会被忽略。
    public func handle(_ websocketEvent: WebSocketServerEvent) async {
        guard let event = GroupInvitationEvent(event: websocketEvent) else { return }
        if let token = tokenProvider() {
            await contactsController.refreshGroupInvitationBadge(token: token)
        }
        NotificationCenter.default.post(name: Self.didReceiveInvitation, object: nil)
        guard !alertedInvitationIDs.contains(event.invitationID) else { return }
        alertedInvitationIDs.append(event.invitationID)
        if alertedInvitationIDs.count > Self.alertedLimit {
            alertedInvitationIDs.removeFirst(alertedInvitationIDs.count - Self.alertedLimit)
        }
        banner = GroupInvitationBannerItem(
            id: event.invitationID,
            title: RedCodeL10n.string("group_invitation_notify_title"),
            text: event.bannerText
        )
    }

    public func dismissBanner() {
        banner = nil
    }
}

/// 顶部提醒条：点击进入群邀请页，数秒后自动消失。
public struct GroupInvitationBannerHost: ViewModifier {
    @ObservedObject var notifier: GroupInvitationNotifier
    let onOpen: () -> Void
    @Environment(\.v4Theme) private var theme

    public func body(content: Content) -> some View {
        content.overlay(alignment: .top) {
            if let banner = notifier.banner {
                Button {
                    notifier.dismissBanner()
                    onOpen()
                } label: {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(banner.title)
                            .font(theme.font(.md, weight: .bold))
                        Text(banner.text)
                            .font(theme.font(.sm))
                            .lineLimit(2)
                    }
                    .foregroundColor(theme.colors.text)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(12)
                    .background(V4GlassBackground(RoundedRectangle(cornerRadius: 16, style: .continuous)))
                    .shadow(color: Color.black.opacity(0.18), radius: 8, x: 0, y: 2)
                    .padding(.horizontal, 12)
                    .padding(.top, 8)
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("group-invitation.banner")
                .transition(.move(edge: .top).combined(with: .opacity))
                .task(id: banner.id) {
                    try? await Task.sleep(nanoseconds: 5_000_000_000)
                    if notifier.banner?.id == banner.id { notifier.dismissBanner() }
                }
            }
        }
        .animation(.easeInOut(duration: 0.2), value: notifier.banner)
    }
}

public extension View {
    func groupInvitationBanner(_ notifier: GroupInvitationNotifier, onOpen: @escaping () -> Void) -> some View {
        modifier(GroupInvitationBannerHost(notifier: notifier, onOpen: onOpen))
    }
}
