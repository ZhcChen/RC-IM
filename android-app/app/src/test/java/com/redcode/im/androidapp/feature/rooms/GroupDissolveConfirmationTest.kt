package com.redcode.im.androidapp.feature.rooms

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class GroupDissolveConfirmationTest {
    @Test
    fun exactNameMatchesAndSurroundingWhitespaceIsIgnored() {
        assertTrue(dissolveConfirmationMatches("产品讨论组", "产品讨论组"))
        assertTrue(dissolveConfirmationMatches("  产品讨论组 ", "产品讨论组"))
    }

    @Test
    fun differentOrEmptyInputDoesNotMatch() {
        assertFalse(dissolveConfirmationMatches("", "产品讨论组"))
        assertFalse(dissolveConfirmationMatches("产品讨论", "产品讨论组"))
        assertFalse(dissolveConfirmationMatches("", ""))
        assertFalse(dissolveConfirmationMatches("  ", "  "))
    }
}
