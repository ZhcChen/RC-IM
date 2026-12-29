package com.redcode.im.androidapp.core.validation

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

object PasswordPolicy {
    fun validate(input: String): ValidationResult =
        when {
            input.length < 6 -> ValidationResult.Invalid(AppText.string(R.string.g3_password_too_short))
            input.length > 128 -> ValidationResult.Invalid(AppText.string(R.string.g3_password_too_long))
            input.any(Char::isWhitespace) -> ValidationResult.Invalid(AppText.string(R.string.g3_password_no_whitespace))
            else -> ValidationResult.Valid
        }
}
