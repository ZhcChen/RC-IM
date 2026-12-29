import Foundation
import RedCodeNetworking

/// 好友申请处理时间与按日分组（011 T038，原中文特供版差异 D21；2026-12-02 起所有用户可用，不读取权益）。
///
/// 行为对齐 v3 `desktop-flutter/lib/features/contacts/contacts_request_dates.dart`：
/// - 行内时间：今天「今天 HH:mm」、昨天「昨天 HH:mm」、今年内 `MM-dd HH:mm`、跨年 `yyyy-MM-dd`，按本地时区；
/// - 已处理的申请按处理时间（`responded_at`，缺失时退回 `created_at`）的本地日期分组，日期新的在前；
/// - 组标题右侧是当日通过人数，口径为“别人加我、我点了通过”（`is_incoming && accepted`）且有处理时间。
/// 待处理的申请不参与分组，保持原有置顶。iOS 与 macOS 共用，界面各自接入。
///
/// 日期一律按**公历**计算（T038 审查第 1 条）：系统日历设为佛历、和历、伊斯兰历等时，`Calendar.current`
/// 给出的年、月、日不是公历，会和 Android（`java.time` ISO 日历）及 v3 不一致。传入的日历只取时区。
public enum FriendRequestDates {
    /// 公历 + 本机当前时区；每次调用都重新取时区，页面定时刷新时能跟上系统时区变化。
    public static func calendar(timeZone: TimeZone = .current) -> Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = timeZone
        return calendar
    }

    /// 只保留调用方日历的时区，历法固定为公历。
    static func gregorian(_ calendar: Calendar) -> Calendar {
        calendar.identifier == .gregorian ? calendar : Self.calendar(timeZone: calendar.timeZone)
    }

    /// 列表里这条申请“发生”的时间：待处理按收到时间，已处理按处理时间（缺失时退回收到时间）。
    public static func eventTime(_ request: FriendRequestInfo) -> Date? {
        request.status == .pending ? request.createdAt : (request.respondedAt ?? request.createdAt)
    }

    /// 是否计入“当日通过人数”。
    public static func countsAsAcceptedIncoming(_ request: FriendRequestInfo) -> Bool {
        request.isIncoming && request.status == .accepted && request.respondedAt != nil
    }

    // MARK: 行内时间

    /// 行内时间的结构化结果，便于单测与各端本地化。
    public enum TimeLabel: Equatable, Sendable {
        /// `HH:mm`
        case today(String)
        /// `HH:mm`
        case yesterday(String)
        /// `MM-dd HH:mm`
        case thisYear(String)
        /// `yyyy-MM-dd`
        case earlier(String)
    }

    /// 两个时刻在 `calendar` 时区下相差的自然日数（按日历日，夏令时切换日不少算）。
    static func daysBetween(_ earlier: Date, _ later: Date, calendar: Calendar) -> Int {
        let from = calendar.startOfDay(for: earlier)
        let to = calendar.startOfDay(for: later)
        return calendar.dateComponents([.day], from: from, to: to).day ?? 0
    }

    public static func timeLabel(_ date: Date, now: Date = Date(), calendar: Calendar = FriendRequestDates.calendar()) -> TimeLabel {
        let calendar = gregorian(calendar)
        let parts = calendar.dateComponents([.year, .month, .day, .hour, .minute], from: date)
        let clock = "\(two(parts.hour)):\(two(parts.minute))"
        let days = daysBetween(date, now, calendar: calendar)
        // 时钟偏差导致的“未来”时间按今天显示。
        if days <= 0 { return .today(clock) }
        if days == 1 { return .yesterday(clock) }
        if parts.year == calendar.component(.year, from: now) {
            return .thisYear("\(two(parts.month))-\(two(parts.day)) \(clock)")
        }
        return .earlier("\(parts.year ?? 0)-\(two(parts.month))-\(two(parts.day))")
    }

    /// 行内时间文案（“今天 / 昨天”前缀随界面语言）。
    public static func timeText(
        _ date: Date,
        now: Date = Date(),
        calendar: Calendar = FriendRequestDates.calendar(),
        language: AppLanguage? = nil
    ) -> String {
        switch timeLabel(date, now: now, calendar: calendar) {
        case let .today(clock):
            return RedCodeL10n.format("contacts_request_time_today", clock, language: language)
        case let .yesterday(clock):
            return RedCodeL10n.format("contacts_request_time_yesterday", clock, language: language)
        case let .thisYear(text), let .earlier(text):
            return text
        }
    }

    // MARK: 分组

    public struct DayGroup: Equatable, Identifiable, Sendable {
        /// 本地日期的零点；申请既无处理时间也无收到时间时为 nil（排在最后）。
        public let day: Date?
        public let requests: [FriendRequestInfo]
        /// 这一天“我通过了别人的申请”的人数。
        public let acceptedIncoming: Int
        /// 本地日期 `yyyy-MM-dd`（无时间时为 `none`），用作列表与无障碍标识。
        public let key: String

        public var id: String { key }
    }

    public struct Sections: Equatable, Sendable {
        /// 待处理的申请，保持传入顺序（置顶）。
        public let pending: [FriendRequestInfo]
        /// 已处理的申请按处理日期分组，日期新的在前；组内按处理时间倒序。
        public let days: [DayGroup]
    }

    public static func sections(_ requests: [FriendRequestInfo], calendar: Calendar = FriendRequestDates.calendar()) -> Sections {
        let calendar = gregorian(calendar)
        let pending = requests.filter { $0.status == .pending }
        let handled = requests.enumerated()
            .filter { $0.element.status != .pending }
            .sorted { lhs, rhs in
                let left = eventTime(lhs.element) ?? .distantPast
                let right = eventTime(rhs.element) ?? .distantPast
                return left != right ? left > right : lhs.offset < rhs.offset
            }
            .map(\.element)
        var order: [Date?] = []
        var byDay: [Date?: [FriendRequestInfo]] = [:]
        for request in handled {
            let day = eventTime(request).map { calendar.startOfDay(for: $0) }
            if byDay[day] == nil { order.append(day) }
            byDay[day, default: []].append(request)
        }
        let days = order.map { day in
            let items = byDay[day] ?? []
            let key = day.map { date -> String in
                let parts = calendar.dateComponents([.year, .month, .day], from: date)
                return "\(parts.year ?? 0)-\(two(parts.month))-\(two(parts.day))"
            } ?? "none"
            return DayGroup(
                day: day, requests: items, acceptedIncoming: items.filter(countsAsAcceptedIncoming).count, key: key
            )
        }
        return Sections(pending: pending, days: days)
    }

    // MARK: 组标题

    /// 组标题日期：“今天 / 昨天 / 11月20日”，跨年带年份（格式随界面语言）。
    public static func dayText(
        _ day: Date,
        now: Date = Date(),
        calendar: Calendar = FriendRequestDates.calendar(),
        language: AppLanguage? = nil
    ) -> String {
        let calendar = gregorian(calendar)
        let days = daysBetween(day, now, calendar: calendar)
        if days <= 0 { return RedCodeL10n.string("contacts_request_day_today", language: language) }
        if days == 1 { return RedCodeL10n.string("contacts_request_day_yesterday", language: language) }
        let parts = calendar.dateComponents([.year, .month, .day], from: day)
        let month = parts.month ?? 0
        let date = parts.day ?? 0
        if parts.year == calendar.component(.year, from: now) {
            return RedCodeL10n.format("contacts_request_day_date", month, date, language: language)
        }
        return RedCodeL10n.format("contacts_request_day_date_year", String(parts.year ?? 0), month, date, language: language)
    }

    /// 组标题右侧“当日通过 N 人”（其他语言为“标签: N”，避免单复数）；N 为 0 时返回 nil（只显示日期）。
    public static func acceptedText(_ count: Int, language: AppLanguage? = nil) -> String? {
        guard count > 0 else { return nil }
        return RedCodeL10n.format("contacts_request_day_accepted", count, language: language)
    }

    private static func two(_ value: Int?) -> String {
        let number = value ?? 0
        return number < 10 ? "0\(number)" : "\(number)"
    }
}
