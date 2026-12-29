package com.redcode.im.androidapp.feature.auth

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.data.settings.RemoteSettingsRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AccountPhoneInputTest {
    private val mexico = AccountPhoneRule(countryCode = "52", localLength = 10)

    @Test
    fun effectiveOrNull_acceptsValidRuleAndStripsPlus() {
        assertEquals(mexico, mexico.effectiveOrNull())
        assertEquals(mexico, AccountPhoneRule(" +52 ", 10).effectiveOrNull())
    }

    @Test
    fun effectiveOrNull_rejectsMissingOrInvalidRule() {
        assertNull((null as AccountPhoneRule?).effectiveOrNull())
        assertNull(AccountPhoneRule("", 10).effectiveOrNull())
        assertNull(AccountPhoneRule("12345", 10).effectiveOrNull())
        assertNull(AccountPhoneRule("5a", 10).effectiveOrNull())
        assertNull(AccountPhoneRule("52", 3).effectiveOrNull())
        assertNull(AccountPhoneRule("52", 16).effectiveOrNull())
    }

    @Test
    fun isPhoneAccountMode_registerAlwaysPhoneLoginDefaultsToPhone() {
        assertFalse(isPhoneAccountMode(null, AuthMode.Login, useOtherAccount = false))
        assertFalse(isPhoneAccountMode(null, AuthMode.Register, useOtherAccount = false))
        assertTrue(isPhoneAccountMode(mexico, AuthMode.Login, useOtherAccount = false))
        assertFalse(isPhoneAccountMode(mexico, AuthMode.Login, useOtherAccount = true))
        assertTrue(isPhoneAccountMode(mexico, AuthMode.Register, useOtherAccount = true))
    }

    @Test
    fun filterPhoneLocalNumber_keepsAsciiDigitsUpToLocalLength() {
        assertEquals("5512345678", filterPhoneLocalNumber("55 1234-5678", mexico))
        assertEquals("5512345678", filterPhoneLocalNumber("551234567890", mexico))
        assertEquals("55", filterPhoneLocalNumber("5a5b", mexico))
        // 全角/其它脚本数字不算 ASCII 数字
        assertEquals("", filterPhoneLocalNumber("５５٣", mexico))
        assertEquals("", filterPhoneLocalNumber("", mexico))
    }

    @Test
    fun filterPhoneLocalNumber_stripsPastedCountryCode() {
        assertEquals("5512345678", filterPhoneLocalNumber("+52 55 1234 5678", mexico))
        assertEquals("5512345678", filterPhoneLocalNumber("525512345678", mexico))
        // 长度不等于「区号 + 本地位数」时不猜测区号
        assertEquals("5255123456", filterPhoneLocalNumber("52551234567", mexico))
    }

    @Test
    fun isPhoneLocalNumberComplete_requiresExactLength() {
        assertTrue(isPhoneLocalNumberComplete("5512345678", mexico))
        assertFalse(isPhoneLocalNumberComplete("551234567", mexico))
        assertFalse(isPhoneLocalNumberComplete("", mexico))
        assertFalse(isPhoneLocalNumberComplete("55123456a8", mexico))
    }

    @Test
    fun composePhoneAccountName_prefixesCountryCodeWithoutPlus() {
        assertEquals("525512345678", composePhoneAccountName("5512345678", mexico))
    }

    @Test
    fun remoteSettings_parsesAccountPhoneRuleAndClearsWhenAbsent() =
        runTest {
            val withRule =
                RecordingTransport(
                    HttpResponse(200, """{"app_name":"RedCode IM","account_phone_rule":{"country_code":"52","local_length":10}}"""),
                )
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), withRule))
            assertEquals(mexico, repository.refreshGeneralSettings().accountPhoneRule)

            val withoutRule = RecordingTransport(HttpResponse(200, """{"app_name":"RedCode IM"}"""))
            val legacy = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), withoutRule))
            assertNull(legacy.refreshGeneralSettings().accountPhoneRule)
        }
}
