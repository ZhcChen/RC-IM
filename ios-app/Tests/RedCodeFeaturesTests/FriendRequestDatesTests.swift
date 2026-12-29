import XCTest
@testable import RedCodeFeatures
import RedCodeCore
import RedCodeNetworking

/// 011 T038：好友申请处理时间格式、按处理日期分组与“当日通过人数”口径（行为对齐 v3 特供版 D21）。
final class FriendRequestDatesTests: XCTestCase {
    private let me = AuthUser(id: "me", username: "me")
    private let peer = AuthUser(id: "peer", username: "peer")

    private func calendar(_ hours: Int) -> Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(secondsFromGMT: hours * 3600)!
        return calendar
    }

    /// UTC 时刻（年-月-日 时:分）。
    private func utc(_ year: Int, _ month: Int, _ day: Int, _ hour: Int = 0, _ minute: Int = 0) -> Date {
        var components = DateComponents(year: year, month: month, day: day, hour: hour, minute: minute)
        components.timeZone = TimeZone(secondsFromGMT: 0)
        return Calendar(identifier: .gregorian).date(from: components)!
    }

    private func request(
        _ id: String,
        status: FriendRequestStatus,
        incoming: Bool = true,
        created: Date? = nil,
        responded: Date? = nil
    ) -> FriendRequestInfo {
        FriendRequestInfo(
            id: id,
            requester: incoming ? peer : me,
            addressee: incoming ? me : peer,
            status: status,
            createdAt: created,
            respondedAt: responded,
            isIncoming: incoming
        )
    }

    // MARK: 时间格式

    func testTimeLabelTodayYesterdayThisYearAndEarlier() {
        let cal = calendar(0)
        let now = utc(2026, 12, 2, 15, 30)
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 12, 2, 9, 5), now: now, calendar: cal), .today("09:05"))
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 12, 2, 0, 0), now: now, calendar: cal), .today("00:00"))
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 12, 1, 23, 59), now: now, calendar: cal), .yesterday("23:59"))
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 11, 30, 8, 1), now: now, calendar: cal), .thisYear("11-30 08:01"))
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 1, 1, 0, 0), now: now, calendar: cal), .thisYear("01-01 00:00"))
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2025, 12, 31, 23, 0), now: now, calendar: cal), .earlier("2025-12-31"))
        // 时钟偏差导致的未来时间按今天。
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 12, 3, 1, 0), now: now, calendar: cal), .today("01:00"))
    }

    /// 1 月 1 日看 12 月 31 日：昨天优先于跨年。
    func testYesterdayAcrossYearBoundary() {
        let cal = calendar(0)
        let now = utc(2027, 1, 1, 8, 0)
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 12, 31, 22, 10), now: now, calendar: cal), .yesterday("22:10"))
        XCTAssertEqual(FriendRequestDates.timeLabel(utc(2026, 12, 30, 22, 10), now: now, calendar: cal), .earlier("2026-12-30"))
    }

    /// 同一 UTC 时刻在不同本地时区落在不同日期。
    func testTimeLabelFollowsLocalTimeZone() {
        let instant = utc(2026, 12, 1, 18, 30) // 北京 12-02 02:30，墨西哥城 12-01 12:30
        let now = utc(2026, 12, 2, 4, 0)       // 北京 12-02 12:00，墨西哥城 12-01 22:00
        XCTAssertEqual(FriendRequestDates.timeLabel(instant, now: now, calendar: calendar(8)), .today("02:30"))
        XCTAssertEqual(FriendRequestDates.timeLabel(instant, now: now, calendar: calendar(-6)), .today("12:30"))
        let laterNow = utc(2026, 12, 2, 18, 0) // 北京 12-03 02:00，墨西哥城 12-02 12:00
        XCTAssertEqual(FriendRequestDates.timeLabel(instant, now: laterNow, calendar: calendar(8)), .yesterday("02:30"))
        XCTAssertEqual(FriendRequestDates.timeLabel(instant, now: laterNow, calendar: calendar(-6)), .yesterday("12:30"))
        // 再往后一天（东八区现在 12-04 01:00）：显示 MM-dd HH:mm。
        XCTAssertEqual(
            FriendRequestDates.timeLabel(instant, now: utc(2026, 12, 3, 17, 0), calendar: calendar(8)),
            .thisYear("12-02 02:30")
        )
    }

    func testTimeTextPrefixFollowsLanguage() {
        let cal = calendar(0)
        let now = utc(2026, 12, 2, 15, 30)
        XCTAssertEqual(FriendRequestDates.timeText(utc(2026, 12, 2, 9, 5), now: now, calendar: cal, language: .simplifiedChinese), "今天 09:05")
        XCTAssertEqual(FriendRequestDates.timeText(utc(2026, 12, 1, 9, 5), now: now, calendar: cal, language: .simplifiedChinese), "昨天 09:05")
        XCTAssertEqual(FriendRequestDates.timeText(utc(2026, 12, 2, 9, 5), now: now, calendar: cal, language: .spanish), "Hoy 09:05")
        XCTAssertEqual(FriendRequestDates.timeText(utc(2026, 12, 1, 9, 5), now: now, calendar: cal, language: .english), "Yesterday 09:05")
        XCTAssertEqual(FriendRequestDates.timeText(utc(2026, 3, 4, 9, 5), now: now, calendar: cal, language: .spanish), "03-04 09:05")
        XCTAssertEqual(FriendRequestDates.timeText(utc(2024, 3, 4, 9, 5), now: now, calendar: cal, language: .spanish), "2024-03-04")
    }

    // MARK: 组标题

    func testDayTextAndAcceptedText() {
        let cal = calendar(0)
        let now = utc(2026, 12, 2, 15, 30)
        XCTAssertEqual(FriendRequestDates.dayText(utc(2026, 12, 2), now: now, calendar: cal, language: .simplifiedChinese), "今天")
        XCTAssertEqual(FriendRequestDates.dayText(utc(2026, 12, 1), now: now, calendar: cal, language: .simplifiedChinese), "昨天")
        XCTAssertEqual(FriendRequestDates.dayText(utc(2026, 11, 20), now: now, calendar: cal, language: .simplifiedChinese), "11月20日")
        XCTAssertEqual(FriendRequestDates.dayText(utc(2025, 11, 20), now: now, calendar: cal, language: .simplifiedChinese), "2025年11月20日")
        XCTAssertEqual(FriendRequestDates.dayText(utc(2026, 11, 20), now: now, calendar: cal, language: .spanish), "20/11")
        XCTAssertEqual(FriendRequestDates.dayText(utc(2025, 11, 20), now: now, calendar: cal, language: .spanish), "20/11/2025")
        XCTAssertEqual(FriendRequestDates.dayText(utc(2026, 11, 20), now: now, calendar: cal, language: .english), "11/20")
        XCTAssertEqual(FriendRequestDates.acceptedText(3, language: .simplifiedChinese), "当日通过 3 人")
        XCTAssertEqual(FriendRequestDates.acceptedText(3, language: .traditionalChinese), "當日通過 3 人")
        XCTAssertEqual(FriendRequestDates.acceptedText(2, language: .english), "Accepted: 2")
        XCTAssertEqual(FriendRequestDates.acceptedText(1, language: .spanish), "Aceptados: 1")
        XCTAssertNil(FriendRequestDates.acceptedText(0, language: .simplifiedChinese), "0 人只显示日期")
    }

    /// 9 种语言都有新增文案（不回退到 key 本身或英文以外的缺省）。
    func testAllLanguagesHaveStrings() {
        let keys = [
            "contacts_request_time_today", "contacts_request_time_yesterday", "contacts_request_day_today",
            "contacts_request_day_yesterday", "contacts_request_day_date", "contacts_request_day_date_year",
            "contacts_request_day_accepted",
        ]
        for language in AppLanguage.allCases {
            guard let bundle = RedCodeL10n.bundle(for: language) else {
                XCTFail("\(language) 缺少 lproj")
                continue
            }
            for key in keys {
                let value = bundle.localizedString(forKey: key, value: "__missing__", table: "L10nContacts")
                XCTAssertNotEqual(value, "__missing__", "\(language) 缺少 \(key)")
            }
        }
    }

    // MARK: 分组与计数

    func testSectionsKeepPendingOnTopAndGroupHandledByRespondedDay() {
        let cal = calendar(0)
        let items = [
            request("p1", status: .pending, created: utc(2026, 12, 2, 10)),
            request("a-old", status: .accepted, created: utc(2026, 11, 1), responded: utc(2026, 12, 1, 9)),
            request("a-today-1", status: .accepted, created: utc(2026, 11, 30), responded: utc(2026, 12, 2, 8)),
            request("p2", status: .pending, created: utc(2026, 11, 20)),
            request("d-today", status: .declined, created: utc(2026, 12, 1), responded: utc(2026, 12, 2, 11)),
            request("a-today-2", status: .accepted, created: utc(2026, 10, 1), responded: utc(2026, 12, 2, 12)),
        ]
        let sections = FriendRequestDates.sections(items, calendar: cal)
        XCTAssertEqual(sections.pending.map(\.id), ["p1", "p2"], "待处理不参与分组，保持传入顺序")
        XCTAssertEqual(sections.days.map(\.key), ["2026-12-02", "2026-12-01"])
        XCTAssertEqual(sections.days[0].requests.map(\.id), ["a-today-2", "d-today", "a-today-1"], "组内按处理时间倒序")
        XCTAssertEqual(sections.days[0].acceptedIncoming, 2, "拒绝的不计")
        XCTAssertEqual(sections.days[1].requests.map(\.id), ["a-old"])
        XCTAssertEqual(sections.days[1].acceptedIncoming, 1, "按处理时间而不是收到时间计数")
    }

    func testAcceptedCountExcludesOutgoingDeclinedWithdrawnAndMissingRespondedAt() {
        let cal = calendar(0)
        let day = utc(2026, 12, 2, 10)
        let items = [
            request("in-accepted", status: .accepted, incoming: true, created: utc(2026, 12, 1), responded: day),
            request("out-accepted", status: .accepted, incoming: false, created: utc(2026, 12, 1), responded: day),
            request("in-declined", status: .declined, incoming: true, created: utc(2026, 12, 1), responded: day),
            request("out-withdrawn", status: .withdrawn, incoming: false, created: utc(2026, 12, 1), responded: day),
            // 缺处理时间：按收到时间归组，但不计入通过人数。
            request("in-accepted-no-time", status: .accepted, incoming: true, created: utc(2026, 12, 2, 1)),
        ]
        let sections = FriendRequestDates.sections(items, calendar: cal)
        XCTAssertEqual(sections.days.count, 1)
        XCTAssertEqual(sections.days[0].requests.count, 5)
        XCTAssertEqual(sections.days[0].acceptedIncoming, 1)
        XCTAssertTrue(FriendRequestDates.countsAsAcceptedIncoming(items[0]))
        XCTAssertFalse(FriendRequestDates.countsAsAcceptedIncoming(items[1]), "发出的申请不计")
        XCTAssertFalse(FriendRequestDates.countsAsAcceptedIncoming(items[2]), "拒绝的不计")
        XCTAssertFalse(FriendRequestDates.countsAsAcceptedIncoming(items[4]), "无处理时间不计")
    }

    /// 处理时间跨本地午夜：东八区与西六区分组与计数不同。
    func testGroupingUsesLocalDateOfRespondedAt() {
        let items = [
            request("a1", status: .accepted, created: utc(2026, 11, 30), responded: utc(2026, 12, 1, 17)), // 东八区 12-02 01:00
            request("a2", status: .accepted, created: utc(2026, 11, 30), responded: utc(2026, 12, 1, 15)), // 东八区 12-01 23:00
        ]
        let east = FriendRequestDates.sections(items, calendar: calendar(8))
        XCTAssertEqual(east.days.map(\.key), ["2026-12-02", "2026-12-01"])
        XCTAssertEqual(east.days.map(\.acceptedIncoming), [1, 1])
        let utcSections = FriendRequestDates.sections(items, calendar: calendar(0))
        XCTAssertEqual(utcSections.days.map(\.key), ["2026-12-01"])
        XCTAssertEqual(utcSections.days.map(\.acceptedIncoming), [2])
    }

    func testEventTimeUsesCreatedForPendingAndRespondedForHandled() {
        let created = utc(2026, 12, 1)
        let responded = utc(2026, 12, 2)
        XCTAssertEqual(FriendRequestDates.eventTime(request("p", status: .pending, created: created, responded: responded)), created)
        XCTAssertEqual(FriendRequestDates.eventTime(request("a", status: .accepted, created: created, responded: responded)), responded)
        XCTAssertEqual(FriendRequestDates.eventTime(request("d", status: .declined, created: created)), created, "缺处理时间退回收到时间")
        let none = FriendRequestDates.sections([request("x", status: .declined)], calendar: calendar(0))
        XCTAssertEqual(none.days.map(\.key), ["none"])
    }

    // MARK: 非公历系统日历（审查第 1 条）

    /// 系统日历设为佛历、日本和历、伊斯兰历、希伯来历时，结果与公历完全一致（年份、月日、分组 key、组标题）。
    func testNonGregorianCalendarsGiveGregorianResults() {
        let now = utc(2026, 12, 2, 15, 30)
        let dates = [utc(2026, 12, 2, 9, 5), utc(2026, 12, 1, 9, 5), utc(2026, 3, 4, 9, 5), utc(2024, 11, 20, 8)]
        let items = dates.enumerated().map { index, date in
            request("a\(index)", status: .accepted, created: utc(2024, 1, 1), responded: date)
        }
        let reference = calendar(8)
        let expectedLabels = dates.map { FriendRequestDates.timeLabel($0, now: now, calendar: reference) }
        XCTAssertEqual(expectedLabels, [.today("17:05"), .yesterday("17:05"), .thisYear("03-04 17:05"), .earlier("2024-11-20")])
        let expectedKeys = FriendRequestDates.sections(items, calendar: reference).days.map(\.key)
        XCTAssertEqual(expectedKeys, ["2026-12-02", "2026-12-01", "2026-03-04", "2024-11-20"])
        let identifiers: [Calendar.Identifier] = [.buddhist, .japanese, .islamicUmmAlQura, .hebrew, .republicOfChina, .persian]
        for identifier in identifiers {
            var system = Calendar(identifier: identifier)
            system.timeZone = TimeZone(secondsFromGMT: 8 * 3600)!
            XCTAssertEqual(
                dates.map { FriendRequestDates.timeLabel($0, now: now, calendar: system) }, expectedLabels, "\(identifier)"
            )
            XCTAssertEqual(FriendRequestDates.sections(items, calendar: system).days.map(\.key), expectedKeys, "\(identifier)")
            XCTAssertEqual(
                FriendRequestDates.dayText(utc(2024, 11, 20), now: now, calendar: system, language: .simplifiedChinese),
                "2024年11月20日", "\(identifier)"
            )
            XCTAssertEqual(
                FriendRequestDates.dayText(utc(2026, 3, 4), now: now, calendar: system, language: .spanish), "4/3", "\(identifier)"
            )
            XCTAssertEqual(
                FriendRequestDates.timeText(utc(2024, 11, 20, 8), now: now, calendar: system, language: .english),
                "2024-11-20", "\(identifier)"
            )
        }
    }

    /// 默认日历固定为公历并取本机当前时区。
    func testDefaultCalendarIsGregorianWithCurrentTimeZone() {
        let calendar = FriendRequestDates.calendar()
        XCTAssertEqual(calendar.identifier, .gregorian)
        XCTAssertEqual(calendar.timeZone, TimeZone.current)
        XCTAssertEqual(FriendRequestDates.calendar(timeZone: TimeZone(identifier: "Asia/Tokyo")!).timeZone.identifier, "Asia/Tokyo")
    }
}
