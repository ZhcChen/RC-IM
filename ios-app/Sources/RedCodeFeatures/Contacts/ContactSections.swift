import Foundation

/// 联系人分组（对应 Android `ContactSections.kt`）：按拼音首字母分组，非拉丁首字符归入 "#"。
public struct ContactSection: Equatable, Identifiable, Sendable {
    public var id: String { letter }
    public let letter: String
    public let contacts: [ContactSummary]
}

/// 把姓名转成拉丁文本的函数；默认使用 CFStringTransform（汉字转拼音并去声调）。
public typealias ContactNameLatinizer = @Sendable (String) -> String

public enum ContactDirectory {
    /// 索引条使用的全部字母（含 "#" 兜底），顺序与 Android `ContactIndexLetters` 一致。
    public static let indexLetters: [String] =
        (UInt8(ascii: "A")...UInt8(ascii: "Z")).map { String(UnicodeScalar($0)) } + ["#"]

    /// 系统拼音转换：`Han-Latin; Latin-ASCII` 的等价实现。转换失败时原样返回。
    public static let systemLatinizer: ContactNameLatinizer = { name in
        let mutable = NSMutableString(string: name)
        guard CFStringTransform(mutable, nil, kCFStringTransformMandarinLatin, false) else {
            return name
        }
        CFStringTransform(mutable, nil, kCFStringTransformStripDiacritics, false)
        return mutable as String
    }

    /// 所属分组字母：拉丁首字母大写，其余（数字、符号、无法转换的字符、空串）归入 "#"。
    public static func sectionLetter(
        for displayName: String,
        latinizer: ContactNameLatinizer = systemLatinizer
    ) -> String {
        let trimmed = displayName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return "#" }
        let latin = latinizer(trimmed).trimmingCharacters(in: .whitespacesAndNewlines)
        guard let first = latin.unicodeScalars.first else { return "#" }
        let upper = String(first).uppercased()
        guard upper.count == 1, let scalar = upper.unicodeScalars.first,
              scalar.value >= 0x41, scalar.value <= 0x5A
        else { return "#" }
        return upper
    }

    /// 按字母分组，组内按拉丁名称排序；"#" 永远排最后。
    public static func sections(
        for contacts: [ContactSummary],
        latinizer: ContactNameLatinizer = systemLatinizer
    ) -> [ContactSection] {
        var buckets: [String: [(key: String, contact: ContactSummary)]] = [:]
        for contact in contacts {
            let letter = sectionLetter(for: contact.displayName, latinizer: latinizer)
            let key = latinizer(contact.displayName).lowercased()
            buckets[letter, default: []].append((key, contact))
        }
        return buckets
            .sorted { lhs, rhs in
                if (lhs.key == "#") != (rhs.key == "#") { return rhs.key == "#" }
                return lhs.key < rhs.key
            }
            .map { letter, members in
                ContactSection(
                    letter: letter,
                    contacts: members
                        .sorted { $0.key < $1.key }
                        .map(\.contact)
                )
            }
    }

    /// 搜索：昵称（含备注）或账号包含关键字，忽略大小写；空关键字返回全部。
    public static func filter(_ contacts: [ContactSummary], query: String) -> [ContactSummary] {
        let keyword = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !keyword.isEmpty else { return contacts }
        return contacts.filter {
            $0.displayName.range(of: keyword, options: [.caseInsensitive, .diacriticInsensitive]) != nil
                || $0.username.range(of: keyword, options: [.caseInsensitive]) != nil
        }
    }

    /// 点击/拖动索引条到某字母时应滚动到的分组：该字母没有联系人时落到其后第一个有联系人的分组，
    /// 之后也没有则落到最后一个分组；没有任何分组返回 nil。
    public static func resolveIndexTarget(letter: String, availableLetters: [String]) -> String? {
        guard !availableLetters.isEmpty, let position = indexLetters.firstIndex(of: letter) else { return nil }
        return availableLetters.first { (indexLetters.firstIndex(of: $0) ?? -1) >= position } ?? availableLetters.last
    }

    /// 由索引条内的纵向位置换算字母（越界夹到首尾）。
    public static func letter(atOffset offset: CGFloat, totalHeight: CGFloat) -> String {
        guard totalHeight > 0 else { return indexLetters[0] }
        let slot = Int(offset / totalHeight * CGFloat(indexLetters.count))
        return indexLetters[min(max(slot, 0), indexLetters.count - 1)]
    }
}
