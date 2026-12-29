package com.redcode.im.androidapp.feature.discover

import com.redcode.im.androidapp.R
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4DiscoverModelsTest {
    private fun stage(phase: QrConfirmPhase, error: String? = null) = v4QrLoginStage(QrLoginConfirmUiState(phase = phase, errorMessage = error))

    @Test
    fun loadingAndPendingMapToTheirOwnStages() {
        assertEquals(V4QrLoginStage.Loading, stage(QrConfirmPhase.Loading))
        assertEquals(V4QrLoginStage.Pending, stage(QrConfirmPhase.Pending, error = "提交失败"))
    }

    @Test
    fun confirmedUsesCheckIconAndKeepsV3Tag() {
        val result = stage(QrConfirmPhase.Confirmed) as V4QrLoginStage.Result
        assertEquals(R.drawable.v4_ic_check, result.icon)
        assertEquals(R.string.login_confirmed, result.title)
        assertEquals(R.string.desktop_now_signed_in, result.text)
        assertEquals("qr-confirm-success", result.tag)
        assertFalse(result.danger)
    }

    @Test
    fun rejectedIsTheOnlyDangerResult() {
        val rejected = stage(QrConfirmPhase.Rejected) as V4QrLoginStage.Result
        assertEquals(R.drawable.v4_ic_close, rejected.icon)
        assertEquals(R.string.login_rejected, rejected.title)
        assertEquals(R.string.login_request_invalid, rejected.text)
        assertEquals("qr-confirm-rejected", rejected.tag)
        assertTrue(rejected.danger)
    }

    @Test
    fun expiredUsesClockIconAndRescanHint() {
        val expired = stage(QrConfirmPhase.Expired) as V4QrLoginStage.Result
        assertEquals(R.drawable.v4_ic_clock, expired.icon)
        assertEquals(R.string.login_request_expired, expired.title)
        assertEquals(R.string.qr_expired_rescan, expired.text)
        assertEquals("qr-confirm-expired", expired.tag)
        assertFalse(expired.danger)
    }

    @Test
    fun errorKeepsServerMessageAndDropsBlankOnes() {
        assertEquals(V4QrLoginStage.Failed("网络异常"), stage(QrConfirmPhase.Error, "网络异常"))
        assertEquals(V4QrLoginStage.Failed(null), stage(QrConfirmPhase.Error, "  "))
        assertEquals(V4QrLoginStage.Failed(null), stage(QrConfirmPhase.Error))
    }

    @Test
    fun rejectLabelSwitchesWhileSubmitting() {
        assertEquals(R.string.reject, v4QrLoginRejectLabel(isSubmitting = false))
        assertEquals(R.string.processing, v4QrLoginRejectLabel(isSubmitting = true))
    }

    @Test
    fun myQrHandlePrefixesAtAndHidesBlankAccounts() {
        assertEquals("@pedro", v4MyQrHandle("pedro"))
        assertEquals("@pedro", v4MyQrHandle("  pedro "))
        assertNull(v4MyQrHandle(""))
        assertNull(v4MyQrHandle("   "))
    }
}
