package com.redcode.im.androidapp.core.validation

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

object AccountName {
    private val pattern = Regex("^[a-zA-Z0-9._-]{3,20}$")

    fun normalize(input: String): String = input.trim()

    fun validate(input: String): ValidationResult {
        val value = normalize(input)
        return when {
            value.isBlank() -> ValidationResult.Invalid(AppText.string(R.string.g3_account_required))
            "@" in value -> ValidationResult.Invalid(AppText.string(R.string.g3_account_email_disabled))
            !pattern.matches(value) -> ValidationResult.Invalid(AppText.string(R.string.g3_account_format_invalid))
            else -> ValidationResult.Valid
        }
    }
}
