package com.redcode.im.androidapp.feature.contacts

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ContactRelation
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4ContactPagesModelsTest {
    // region 扫码名片

    @Test
    fun scanCardActionFollowsRelationAndSentFlag() {
        assertEquals(V4ScanCardAction.Message, v4ScanCardAction(ContactRelation.Friend, requestSent = true))
        assertEquals(V4ScanCardAction.AddFriend, v4ScanCardAction(ContactRelation.None, requestSent = false))
        assertEquals(V4ScanCardAction.RequestSent, v4ScanCardAction(ContactRelation.None, requestSent = true))
        assertEquals(V4ScanCardAction.RequestSent, v4ScanCardAction(ContactRelation.OutgoingPending, requestSent = false))
        assertEquals(V4ScanCardAction.Respond, v4ScanCardAction(ContactRelation.IncomingPending, requestSent = false))
        assertEquals(V4ScanCardAction.None, v4ScanCardAction(ContactRelation.Self, requestSent = false))
    }

    @Test
    fun scanCardRelationTreatsScannedFriendAsFriendOnlyWhenUnknownLocally() {
        assertEquals(ContactRelation.Friend, v4ScanCardRelation(ContactRelation.None, isFriend = true))
        assertEquals(ContactRelation.None, v4ScanCardRelation(ContactRelation.None, isFriend = false))
        assertEquals(ContactRelation.None, v4ScanCardRelation(ContactRelation.None, isFriend = null))
        assertEquals(ContactRelation.IncomingPending, v4ScanCardRelation(ContactRelation.IncomingPending, isFriend = true))
        assertEquals(ContactRelation.Self, v4ScanCardRelation(ContactRelation.Friend, isFriend = true, override = ContactRelation.Self))
    }

    @Test
    fun scanCardHandleRemarkAndDraftRules() {
        assertEquals("@pedro", v4ScanCardHandle("pedro"))
        assertNull(v4ScanCardHandle(""))
        assertNull(v4ScanCardHandle("  "))
        assertEquals("小艾", v4ScanCardRemark("小艾"))
        assertNull(v4ScanCardRemark(null))
        assertNull(v4ScanCardRemark(" "))
        assertEquals("a".repeat(V4_SCAN_CARD_REMARK_MAX), v4ScanCardRemarkDraft("a".repeat(30)))
        assertEquals("短备注", v4ScanCardRemarkDraft("短备注"))
    }

    // endregion

    // region 举报

    @Test
    fun reportReasonsKeepV3OrderAndLabels() {
        assertEquals(listOf("骚扰信息", "欺诈风险", "不当内容", "其他"), V4ReportReasons)
        assertEquals(R.string.report_reason_harassment, v4ReportReasonLabel("骚扰信息"))
        assertEquals(R.string.report_reason_fraud, v4ReportReasonLabel("欺诈风险"))
        assertEquals(R.string.report_reason_inappropriate_content, v4ReportReasonLabel("不当内容"))
        assertEquals(R.string.report_reason_other, v4ReportReasonLabel("其他"))
        assertEquals(R.string.report_reason_other, v4ReportReasonLabel("未知"))
    }

    @Test
    fun screenshotRowIsAddableUntilFourOrWhileIdle() {
        val shot = ReportScreenshot(key = "k", name = "a.png")
        assertTrue(v4ReportCanAddScreenshot(ReportUiState()))
        assertTrue(v4ReportCanAddScreenshot(ReportUiState(screenshots = List(3) { shot })))
        assertFalse(v4ReportCanAddScreenshot(ReportUiState(screenshots = List(4) { shot })))
        assertFalse(v4ReportCanAddScreenshot(ReportUiState(isUploading = true)))
    }

    @Test
    fun reportLabelsCounterAndPhase() {
        assertEquals(R.string.add_screenshots, v4ReportAddLabel(isUploading = false))
        assertEquals(R.string.uploading, v4ReportAddLabel(isUploading = true))
        assertEquals(R.string.submit_report, v4ReportSubmitLabel(isSubmitting = false))
        assertEquals(R.string.submitting, v4ReportSubmitLabel(isSubmitting = true))
        assertEquals("0/500", v4ReportDetailCounter(""))
        assertEquals("4/500", v4ReportDetailCounter("骚扰消息"))
        assertEquals(V4ReportPhase.Form, v4ReportPhase(ReportUiState()))
        assertEquals(V4ReportPhase.Success, v4ReportPhase(ReportUiState(success = true)))
    }

    // endregion
}
