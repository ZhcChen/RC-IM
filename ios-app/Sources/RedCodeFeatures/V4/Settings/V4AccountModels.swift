import Foundation
import RedCodeCore
import RedCodeNetworking

// v4 账号安全 / 设备 / 关于等设置子页的纯逻辑（011 T031）：列表状态选择、设备图标、登录记录按天分组、
// 加密设备分组、版本检查状态。只做显示用的推导，不改控制器行为，便于单测。

/// 列表页显示哪种状态（原型 `loading` / `K.empty({tone:"error"})` / `K.empty` / 列表）。
/// 已有内容时始终显示内容（错误改为行内提示，不把已有列表换成错误页）；没有内容时加载优先于错误，错误优先于空态。
enum V4AccountListPhase: Equatable {
    case loading
    case error(String)
    case empty
    case content

    static func resolve(isLoading: Bool, errorMessage: String?, isEmpty: Bool) -> V4AccountListPhase {
        guard isEmpty else { return .content }
        if isLoading { return .loading }
        if let errorMessage, !errorMessage.isEmpty { return .error(errorMessage) }
        return .empty
    }
}

/// 登录设备 / 登录记录的设备图标与色块（原型 `devIc`：手机 / 笔记本 / 显示器）。
enum V4DeviceIcon {
    static func icon(platform: String?) -> String {
        switch platform?.lowercased() {
        case "android", "ios": "smartphone"
        case "macos": "laptop"
        case "windows", "linux": "monitor"
        case "web": "globe"
        default: "devices"
        }
    }

    static func tint(platform: String?) -> V4IconTint {
        switch platform?.lowercased() {
        case "android": .green
        case "ios": .blue
        case "macos", "windows", "linux": .indigo
        case "web": .teal
        default: .gray
        }
    }

    /// 设备显示名：空或 "unknown" 用“未知设备”。
    static func displayName(_ device: AuthDeviceInfo) -> String {
        let name = device.deviceName.trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty || name.lowercased() == "unknown" ? RedCodeL10n.string("unknown_device_name") : name
    }
}

/// 登录记录按天分组（原型 `HISTORY`：今天 / 昨天 / 日期），组内保持服务端顺序；无时间的记录单独一组放最后。
enum V4LoginHistoryGrouping {
    struct Group: Identifiable, Equatable {
        let id: String
        let title: String
        let records: [LoginHistoryRecord]
    }

    static func groups(
        _ records: [LoginHistoryRecord],
        now: Date = Date(),
        calendar: Calendar = .current,
        language: AppLanguage? = nil
    ) -> [Group] {
        var order: [String] = []
        var buckets: [String: (title: String, records: [LoginHistoryRecord])] = [:]
        let unknownKey = "unknown"
        for record in records {
            let date = record.loginAt.flatMap(MineActivityTime.parse)
            let key: String
            let title: String
            if let date {
                let day = calendar.startOfDay(for: date)
                key = String(Int(day.timeIntervalSince1970))
                title = dayTitle(day, now: now, calendar: calendar, language: language)
            } else {
                key = unknownKey
                title = RedCodeL10n.string("mine_history_time_unknown", language: language)
            }
            if buckets[key] == nil {
                order.append(key)
                buckets[key] = (title, [])
            }
            buckets[key]?.records.append(record)
        }
        // 无时间的组放最后，其余按出现顺序（服务端已按时间倒序）。
        if let index = order.firstIndex(of: unknownKey) {
            order.remove(at: index)
            order.append(unknownKey)
        }
        return order.compactMap { key in
            buckets[key].map { Group(id: key, title: $0.title, records: $0.records) }
        }
    }

    static func dayTitle(_ day: Date, now: Date, calendar: Calendar = .current, language: AppLanguage? = nil) -> String {
        let today = calendar.startOfDay(for: now)
        if day == today { return RedCodeL10n.string("v4_history_today", language: language) }
        if let yesterday = calendar.date(byAdding: .day, value: -1, to: today), day == yesterday {
            return RedCodeL10n.string("mine_time_yesterday", language: language)
        }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: (language ?? RedCodeL10n.effectiveLanguage).languageTag)
        formatter.setLocalizedDateFormatFromTemplate(calendar.isDate(day, equalTo: today, toGranularity: .year) ? "dMMM" : "dMMMy")
        return formatter.string(from: day)
    }

    /// 组内右侧时间（时:分）；解析失败时回落为现有的相对时间文案。
    static func timeOfDay(_ record: LoginHistoryRecord, calendar: Calendar = .current, language: AppLanguage? = nil) -> String {
        guard let raw = record.loginAt, let date = MineActivityTime.parse(raw) else {
            return LoginHistoryPresentation.timeLabel(record, language: language)
        }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: (language ?? RedCodeL10n.effectiveLanguage).languageTag)
        formatter.setLocalizedDateFormatFromTemplate("Hm")
        return formatter.string(from: date)
    }

    /// 失败的登录尝试数（原型顶部红色提示条）。
    static func failureCount(_ records: [LoginHistoryRecord]) -> Int {
        records.filter { !$0.success }.count
    }

    /// 失败标签文案：服务端原因优先，否则“异常”。
    static func failureTag(_ record: LoginHistoryRecord) -> String {
        let reason = record.failureReason?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return reason.isEmpty ? RedCodeL10n.string("mine_history_abnormal") : reason
    }

    /// 副标题：地点（城市或 IP）· 登录方式。
    static func subtitle(_ record: LoginHistoryRecord) -> String {
        "\(record.locationCity ?? record.ipAddress) · \(LoginHistoryPresentation.method(record.loginMethod))"
    }
}

/// 加密设备分组（原型“待批准 · N”与“已批准设备”）：待批准单独一组；其余当前设备在前，已撤销的放最后。
enum V4E2eeDeviceSections {
    static func split(_ devices: [E2eeDeviceInfo], currentDeviceID: String?) -> (pending: [E2eeDeviceInfo], others: [E2eeDeviceInfo]) {
        let pending = devices.filter { $0.status == "pending_approval" }
        let rest = devices.filter { $0.status != "pending_approval" }
        let rank: (E2eeDeviceInfo) -> Int = { device in
            if device.id == currentDeviceID { return 0 }
            return device.status == "revoked" ? 2 : 1
        }
        let others = rest.enumerated()
            .sorted { lhs, rhs in
                let (l, r) = (rank(lhs.element), rank(rhs.element))
                return l == r ? lhs.offset < rhs.offset : l < r
            }
            .map(\.element)
        return (pending, others)
    }

    static func statusLabel(_ status: String) -> String {
        switch status {
        case "pending_approval": RedCodeL10n.string("pending_approval")
        case "active": RedCodeL10n.string("active")
        case "revoked": RedCodeL10n.string("revoked")
        default: status
        }
    }
}

/// 关于页的版本检查状态（原型 `about` 的 loading / error / 已是最新 / 发现新版本）。
enum V4AboutUpdatePhase: Equatable {
    case checking
    case failed(String?)
    case upToDate
    case available(AppVersionInfo, forced: Bool, hasLink: Bool)

    /// 已有检查结果时以结果为准（重新检查期间不闪回加载态）；没有结果时加载中优先，否则为失败。
    static func resolve(versionCheck: VersionCheckResult?, isLoading: Bool, errorMessage: String?, hasLink: Bool) -> V4AboutUpdatePhase {
        if let check = versionCheck {
            if check.hasUpdate, let latest = check.latest {
                return .available(latest, forced: latest.mandatory, hasLink: hasLink)
            }
            return .upToDate
        }
        return isLoading ? .checking : .failed(errorMessage)
    }
}
