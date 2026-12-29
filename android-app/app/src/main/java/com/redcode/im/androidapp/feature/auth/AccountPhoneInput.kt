package com.redcode.im.androidapp.feature.auth

import com.redcode.im.androidapp.core.model.AccountPhoneRule

/**
 * 注册/登录页的「账号手机号规则」纯函数（规则来自 `GET /settings/general` 的 `account_phone_rule`）。
 *
 * 服务端约束：区号 1–4 位数字、号码 4–15 位；不满足时客户端视为规则未生效，保持普通账号输入。
 */
private const val MIN_COUNTRY_CODE_LENGTH = 1
private const val MAX_COUNTRY_CODE_LENGTH = 4
private val LOCAL_LENGTH_RANGE = 4..15

private fun Char.isAsciiDigit(): Boolean = this in '0'..'9'

/** 返回可用于界面的规则（区号去掉 `+` 与空白）；字段缺失或不合法时返回 null。 */
fun AccountPhoneRule?.effectiveOrNull(): AccountPhoneRule? {
    val rule = this ?: return null
    val countryCode = rule.countryCode.trim().removePrefix("+").trim()
    if (countryCode.length !in MIN_COUNTRY_CODE_LENGTH..MAX_COUNTRY_CODE_LENGTH) return null
    if (!countryCode.all { it.isAsciiDigit() }) return null
    if (rule.localLength !in LOCAL_LENGTH_RANGE) return null
    return AccountPhoneRule(countryCode = countryCode, localLength = rule.localLength)
}

/** 是否显示手机号输入：规则生效时注册页固定手机号；登录页默认手机号，用户可切到「其他账号」。 */
fun isPhoneAccountMode(rule: AccountPhoneRule?, mode: AuthMode, useOtherAccount: Boolean): Boolean =
    rule != null && (mode == AuthMode.Register || !useOtherAccount)

/**
 * 过滤手机号输入：只保留 ASCII 数字，最多 [AccountPhoneRule.localLength] 位。
 * 粘贴完整号码（如 `+52 55 1234 5678`）时去掉重复的区号，只留本地号码。
 */
fun filterPhoneLocalNumber(raw: String, rule: AccountPhoneRule): String {
    val digits = raw.filter { it.isAsciiDigit() }
    val withoutCountryCode =
        if (digits.length == rule.countryCode.length + rule.localLength && digits.startsWith(rule.countryCode)) {
            digits.substring(rule.countryCode.length)
        } else {
            digits
        }
    return withoutCountryCode.take(rule.localLength)
}

/** 位数是否正好等于规则要求。 */
fun isPhoneLocalNumberComplete(localNumber: String, rule: AccountPhoneRule): Boolean =
    localNumber.length == rule.localLength && localNumber.all { it.isAsciiDigit() }

/** 提交给服务端的 username：区号 + 本地号码（纯数字，不带 `+`）。 */
fun composePhoneAccountName(localNumber: String, rule: AccountPhoneRule): String =
    rule.countryCode + localNumber
