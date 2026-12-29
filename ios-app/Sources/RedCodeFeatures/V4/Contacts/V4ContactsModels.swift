import Foundation
import RedCodeCore
import RedCodeNetworking

// v4 联系人模块（011 T028）的纯逻辑：搜索、行模型、隐私相关显示（最后在线 / 手机号）、好友申请状态、
// 添加好友输入、黑名单时间。不依赖 SwiftUI，见 `V4ContactsModelTests`。
//
// 隐私规则（FR-024～026）全部由服务端执行：客户端只按服务端返回的字段显示——
// `/users/presence` 不可见时给 `last_seen_bucket`、`/users/{id}` 与 `/users/search` 不可见时不带 `phone`。
// v3 服务端没有这些字段时按“不显示隐私相关元素”降级（没有手机号行、没有模糊档位）。

// MARK: - 搜索

public enum V4ContactSearch {
    /// 原型 `contactList`：备注、昵称、用户名任一包含关键字（忽略大小写与重音，用户名可带前导 @）。
    public static func filter(_ contacts: [ContactSummary], query: String) -> [ContactSummary] {
        let keyword = normalized(query)
        guard !keyword.isEmpty else { return contacts }
        return contacts.filter { contact in
            [contact.remark, contact.nickname, contact.username]
                .compactMap { $0 }
                .contains { normalized($0).contains(keyword) }
        }
    }

    static func normalized(_ text: String) -> String {
        var value = text.trimmingCharacters(in: .whitespacesAndNewlines)
        while value.hasPrefix("@") { value.removeFirst() }
        return value.folding(options: [.caseInsensitive, .diacriticInsensitive, .widthInsensitive], locale: nil)
    }
}

// MARK: - 联系人行

/// 联系人行（原型 `contactRow`）：标题备注优先；设了备注时标题后面跟原昵称（灰色）；副标题为在线状态。
public struct V4ContactRowModel: Equatable, Identifiable, Sendable {
    public var id: String { userID }
    public let userID: String
    public let title: String
    /// 有备注时的原昵称（无昵称时为账号）；没有备注时为 nil。
    public let originalName: String?
    /// 在线状态文案；服务端没给（无权查看、旧服务端、接口不可用）时为 nil，行只显示标题。
    public let status: String?
    public let online: Bool

    public init(contact: ContactSummary, presence: UserPresence?, now: Date, calendar: Calendar = .current) {
        userID = contact.userID
        title = contact.displayName
        if let remark = contact.remark?.trimmingCharacters(in: .whitespacesAndNewlines), !remark.isEmpty {
            let nickname = contact.nickname?.trimmingCharacters(in: .whitespacesAndNewlines)
            originalName = (nickname?.isEmpty == false ? nickname : contact.username)
        } else {
            originalName = nil
        }
        let status = V4LastSeen(presence: presence, now: now, calendar: calendar)
        self.status = status?.text
        online = status?.online ?? false
    }
}

// MARK: - 最后在线

/// 最后在线显示（原型 `u.status`）：在线时主色“在线”；可见时精确时间；对方隐藏时服务端的模糊档位；
/// 服务端没返回该用户时 nil（不显示）。
public struct V4LastSeen: Equatable, Sendable {
    public let text: String
    public let online: Bool

    public init?(presence: UserPresence?, now: Date, calendar: Calendar = .current) {
        guard let presence, let text = PresenceText.subtitle(for: presence, now: now, calendar: calendar) else {
            return nil
        }
        self.text = text
        online = presence.online
    }
}

// MARK: - 手机号

public enum V4PhoneFormatter {
    /// 显示用手机号：墨西哥 `52` + 10 位 → `+52 55 1234 9876`（原型示例格式）；其它纯数字 → `+<数字>`；
    /// 已带格式（含空格、+）的原样返回；空白返回 nil。
    public static func display(_ raw: String?) -> String? {
        guard let trimmed = raw?.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty else { return nil }
        guard trimmed.allSatisfy({ ("0"..."9").contains($0) }) else { return trimmed }
        let digits = Array(trimmed)
        if digits.count == 12, trimmed.hasPrefix("52") {
            let local = String(digits[2...])
            let parts = [local.prefix(2), local.dropFirst(2).prefix(4), local.dropFirst(6)].map(String.init)
            return "+52 " + parts.joined(separator: " ")
        }
        return "+" + trimmed
    }
}

/// 资料页里与隐私有关的显示（只看服务端返回）：
/// - 手机号：好友取 `/users/{id}` 的 `phone`，非好友取搜索结果的 `phone`；字段缺省（不可见 / 旧服务端 / 404）时不显示该行。
/// - 最后在线：见 `V4LastSeen`。
public enum V4ProfilePrivacy {
    public static func phone(relation: ContactRelation, detailPhone: String?, searchPhone: String?, restricted: Bool) -> String? {
        guard !restricted else { return nil }
        switch relation {
        case .friend, .selfUser:
            return V4PhoneFormatter.display(detailPhone ?? searchPhone)
        case .none, .incomingPending, .outgoingPending:
            return V4PhoneFormatter.display(searchPhone)
        }
    }
}

// MARK: - 好友申请

/// 好友申请行右侧（原型 `reqRow`）：收到的待处理为“拒绝 / 同意”；发出的待处理为“等待验证”（可撤回时带撤回）；
/// 其余为状态文字（已添加 / 已拒绝 / 已撤回 / 已通过）。
public enum V4FriendRequestTail: Equatable, Sendable {
    case respond
    case waiting(canWithdraw: Bool)
    case status(key: String, positive: Bool)

    public static func resolve(_ request: FriendRequestInfo, canWithdraw: Bool) -> V4FriendRequestTail {
        switch (request.isIncoming, request.status) {
        case (true, .pending): .respond
        case (false, .pending): .waiting(canWithdraw: canWithdraw)
        case (true, .accepted): .status(key: "v4_contacts_request_added", positive: true)
        case (false, .accepted): .status(key: "contacts_request_status_accepted", positive: true)
        case (_, .declined): .status(key: "contacts_request_declined", positive: false)
        case (_, .withdrawn): .status(key: "contacts_request_status_withdrawn", positive: false)
        }
    }
}

// MARK: - 添加好友

public enum V4AddFriendMode: String, CaseIterable, Sendable {
    case phone
    case username
}

/// 添加好友输入（原型 `doSearch`）：手机号模式按账号规则（默认墨西哥 52 + 10 位）拼出完整账号作关键字；
/// 用户名模式去掉前导 @。服务端按纯数字关键字识别“按手机号搜索”，对方关闭“通过手机号找到我”时搜不到。
public enum V4AddFriendQuery {
    public static let defaultRule = AccountPhoneRule(countryCode: "52", localLength: 10)

    public enum InputError: Error, Equatable, Sendable {
        case emptyPhone
        case phoneLength(expected: Int, actual: Int)
        case emptyUsername
        case selfAccount

        public var message: String {
            switch self {
            case .emptyPhone: RedCodeL10n.string("v4_contacts_add_error_empty_phone")
            case let .phoneLength(expected, actual): RedCodeL10n.format("v4_contacts_add_error_phone_length", expected, actual)
            case .emptyUsername: RedCodeL10n.string("v4_contacts_add_error_empty_username")
            case .selfAccount: RedCodeL10n.string("v4_contacts_add_error_self")
            }
        }
    }

    /// 搜索关键字；输入不合法时返回错误（不发请求）。
    public static func keyword(
        mode: V4AddFriendMode,
        input: String,
        rule: AccountPhoneRule?,
        selfAccount: String?
    ) -> Result<String, InputError> {
        let keyword: String
        switch mode {
        case .phone:
            let rule = (rule?.isUsable == true ? rule : nil) ?? defaultRule
            let local = AccountPhoneInput.filterLocalNumber(input, rule: rule)
            let typedDigits = input.filter { ("0"..."9").contains($0) }
            guard !typedDigits.isEmpty else { return .failure(.emptyPhone) }
            guard AccountPhoneInput.isComplete(local, rule: rule) else {
                return .failure(.phoneLength(expected: rule.localLength, actual: local.count))
            }
            keyword = AccountPhoneInput.fullAccount(localNumber: local, rule: rule)
        case .username:
            let trimmed = V4ContactSearch.trimmedUsername(input)
            guard !trimmed.isEmpty else { return .failure(.emptyUsername) }
            keyword = trimmed
        }
        if let selfAccount, !selfAccount.isEmpty, keyword.caseInsensitiveCompare(selfAccount) == .orderedSame {
            return .failure(.selfAccount)
        }
        return .success(keyword)
    }

    /// 手机号输入框显示：本地号码按 2-4-4 分组（原型 `fmtPhone`）。
    public static func formatLocal(_ digits: String) -> String {
        let chars = Array(digits)
        guard chars.count > 2 else { return digits }
        var groups = [String(chars[0..<2])]
        if chars.count > 2 { groups.append(String(chars[2..<min(6, chars.count)])) }
        if chars.count > 6 { groups.append(String(chars[6...])) }
        return groups.joined(separator: " ")
    }
}

extension V4ContactSearch {
    static func trimmedUsername(_ text: String) -> String {
        var value = text.trimmingCharacters(in: .whitespacesAndNewlines)
        while value.hasPrefix("@") { value.removeFirst() }
        return value.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}

/// 搜索结果卡片的按钮状态（原型 `addCard`）。
public enum V4AddFriendCardState: Equatable, Sendable {
    case friend
    case add
    case sent
    case incoming
    /// 对方隐私设置不接受好友申请（服务端 40303）。
    case privacyRejected

    public static func resolve(isFriend: Bool, sent: Bool, rejected: Bool, incoming: Bool) -> V4AddFriendCardState {
        if isFriend { return .friend }
        if rejected { return .privacyRejected }
        if sent { return .sent }
        if incoming { return .incoming }
        return .add
    }
}

// MARK: - 黑名单

public enum V4BlockedDate {
    /// 黑名单“X 加入”里的日期：服务端 `blockedAt`（RFC 3339）→ 本地 `MM-dd`，跨年带年份；解析不了返回 nil。
    public static func display(_ raw: String?, now: Date = Date(), calendar: Calendar = .current) -> String? {
        guard let raw, let date = parse(raw) else { return nil }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: "en_US_POSIX")
        let sameYear = calendar.component(.year, from: date) == calendar.component(.year, from: now)
        formatter.dateFormat = sameYear ? "MM-dd" : "yyyy-MM-dd"
        return formatter.string(from: date)
    }

    static func parse(_ raw: String) -> Date? {
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractional.date(from: raw) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: raw)
    }
}
