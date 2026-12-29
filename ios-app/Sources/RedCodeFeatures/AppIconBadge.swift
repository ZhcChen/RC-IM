import Foundation
import RedCodeCore
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#endif
#if canImport(UserNotifications)
import UserNotifications
#endif

/// 桌面图标未读角标（011 T043）。口径与 macOS Dock 角标 `ChatListPresentation.totalUnreadBadge` 默认一致：
/// 按会话未读累加，不计静音会话（“仅@”会话计入），负数按 0。
///
/// 服务端 APNs 载荷不带 `badge`（`api/src/services/push.rs` 只有 alert / sound），角标只能由客户端在前台按会话列表设置；
/// App 在后台或被杀时角标停在最后一次设置的值。
public enum AppIconBadge {
    public static func count(for chats: [ChatSummary]) -> Int {
        chats.reduce(0) { sum, chat in
            chat.notificationMode == .muted ? sum : sum + max(chat.unreadCount, 0)
        }
    }
}

/// 写系统角标（测试替换）。
public protocol AppIconBadgeSetting: Sendable {
    @MainActor func setBadgeCount(_ count: Int) async
}

/// 系统实现：iOS 16+ 用 `UNUserNotificationCenter.setBadgeCount`，更早版本写 `applicationIconBadgeNumber`。
/// 未授予通知角标权限时系统静默忽略。
public struct SystemAppIconBadgeSetter: AppIconBadgeSetting {
    public init() {}

    @MainActor
    public func setBadgeCount(_ count: Int) async {
        #if canImport(UIKit) && os(iOS)
        if #available(iOS 16.0, *) {
            do {
                try await UNUserNotificationCenter.current().setBadgeCount(count)
            } catch {
                AppLog.warn("badge", "set badge failed", error: error)
            }
        } else {
            UIApplication.shared.applicationIconBadgeNumber = count
        }
        #endif
    }
}

/// 只在角标数变化时写系统（首次总会写一次，覆盖上次进程残留的值）。
@MainActor
public final class AppIconBadgeController {
    public private(set) var appliedCount: Int?
    private let setter: any AppIconBadgeSetting

    public init(setter: any AppIconBadgeSetting = SystemAppIconBadgeSetter()) {
        self.setter = setter
    }

    /// 按会话列表更新角标。
    public func update(chats: [ChatSummary]) async {
        await apply(count: AppIconBadge.count(for: chats))
    }

    /// 桌面图标角标上限：超过 99 只显示 99。
    public static let maxDisplayCount = 99

    public func apply(count: Int) async {
        let next = min(max(count, 0), Self.maxDisplayCount)
        guard appliedCount != next else { return }
        appliedCount = next
        AppLog.info("badge", next == 0 ? "clear count=0" : "set count=\(next)")
        await setter.setBadgeCount(next)
    }

    /// 退出登录：撤掉角标。
    public func clear() async {
        await apply(count: 0)
    }
}
