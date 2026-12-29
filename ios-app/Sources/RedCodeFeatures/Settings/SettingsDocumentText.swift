import Foundation

/// 用户协议 / 隐私政策正文的文本处理（后端公开配置，HTML 转纯文本展示）。页面见 `V4SettingsDocumentPage`
/// （011 T031 收尾：v3 `SettingsDocumentView` 页面已删除，只保留文本处理）。
enum SettingsDocumentText {
    /// HTML 转可读纯文本：换行/段落/列表项保留结构，其余标签去掉并还原常见实体。
    static func plainText(fromHTML value: String) -> String {
        value
            .replacingOccurrences(of: "<br\\s*/?>", with: "\n", options: .regularExpression)
            .replacingOccurrences(of: "<li[^>]*>", with: "• ", options: [.regularExpression, .caseInsensitive])
            .replacingOccurrences(of: "</li>", with: "\n", options: .caseInsensitive)
            .replacingOccurrences(of: "</p>", with: "\n\n", options: .caseInsensitive)
            .replacingOccurrences(of: "</h[1-6]>", with: "\n\n", options: [.regularExpression, .caseInsensitive])
            .replacingOccurrences(of: "<[^>]+>", with: "", options: .regularExpression)
            .replacingOccurrences(of: "&nbsp;", with: " ")
            .replacingOccurrences(of: "&lt;", with: "<")
            .replacingOccurrences(of: "&gt;", with: ">")
            .replacingOccurrences(of: "&quot;", with: "\"")
            .replacingOccurrences(of: "&amp;", with: "&")
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// 服务端给的是 ISO8601 时间戳（可能带小数秒）；界面按当前语言显示日期，解析失败时原样显示。
    static func displayDate(_ raw: String) -> String {
        let withFraction = ISO8601DateFormatter()
        withFraction.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        let plain = ISO8601DateFormatter()
        guard let date = withFraction.date(from: raw) ?? plain.date(from: raw) else { return raw }
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: RedCodeL10n.effectiveLanguage.languageTag)
        formatter.dateStyle = .medium
        formatter.timeStyle = .none
        return formatter.string(from: date)
    }
}
