package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PollChoiceModeTest {
    @Test
    fun defaultIsSingleChoiceAndMapsToMultipleFalse() {
        assertEquals(PollChoiceMode.Single, PollChoiceMode.Default)
        assertFalse(PollChoiceMode.Default.multiple)
        assertTrue(PollChoiceMode.Multiple.multiple)
    }

    @Test
    fun segmentsAreExactlySingleThenMultiple() {
        assertEquals(listOf(PollChoiceMode.Single, PollChoiceMode.Multiple), PollChoiceMode.entries.toList())
    }

    @Test
    fun labelsAndHintsDescribeEachMode() {
        assertEquals(R.string.poll_mode_single, PollChoiceMode.Single.labelRes)
        assertEquals(R.string.poll_mode_multiple, PollChoiceMode.Multiple.labelRes)
        assertEquals("单选", AppText.string(PollChoiceMode.Single.labelRes))
        assertEquals("多选", AppText.string(PollChoiceMode.Multiple.labelRes))
        assertEquals("参与者只能选择一项。", AppText.string(PollChoiceMode.Single.hintRes))
        assertEquals("参与者可以选择多项。", AppText.string(PollChoiceMode.Multiple.hintRes))
    }
}
