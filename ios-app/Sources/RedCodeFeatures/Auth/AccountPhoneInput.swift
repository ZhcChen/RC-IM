import Foundation
import RedCodeNetworking

/// 手机号账号输入的纯逻辑（过滤、拼接、位数校验），登录 / 注册页共用，便于单测。
public enum AccountPhoneInput {
    /// 只保留 ASCII 数字并截到本地号码位数。
    /// 粘贴的完整号码（如 `+52 55 1234 5678`）去掉区号后正好是本地位数时，自动去掉区号。
    public static func filterLocalNumber(_ raw: String, rule: AccountPhoneRule) -> String {
        var digits = String(raw.filter { ("0"..."9").contains($0) })
        if digits.count == rule.countryCode.count + rule.localLength, digits.hasPrefix(rule.countryCode) {
            digits.removeFirst(rule.countryCode.count)
        }
        return String(digits.prefix(rule.localLength))
    }

    /// 位数是否正好等于规则要求。
    public static func isComplete(_ localNumber: String, rule: AccountPhoneRule) -> Bool {
        localNumber.count == rule.localLength && localNumber.allSatisfy { ("0"..."9").contains($0) }
    }

    /// 提交给服务端的账号：区号 + 本地号码，纯数字。
    public static func fullAccount(localNumber: String, rule: AccountPhoneRule) -> String {
        rule.countryCode + localNumber
    }

    /// 输入框前缀，例如 `+52`。
    public static func displayPrefix(rule: AccountPhoneRule) -> String {
        "+" + rule.countryCode
    }

    /// 当前是否使用手机号输入：规则生效时注册页总是手机号，登录页未切到“其他账号”时为手机号。
    public static func usesPhoneInput(rule: AccountPhoneRule?, mode: AuthMode, usesOtherAccount: Bool) -> Bool {
        guard rule != nil else { return false }
        return mode == .register || !usesOtherAccount
    }
}
