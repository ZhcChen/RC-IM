package com.redcode.im.androidapp.update

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class VersionComparatorTest {
    @Test
    fun buildNumberGreaterThanVersionCodeIsNewer() {
        assertTrue(VersionComparator.isNewer(91, "2.0.90", 90, "2.0.89"))
    }

    @Test
    fun equalOrLowerBuildNumberIsNotNewer() {
        assertFalse(VersionComparator.isNewer(90, "2.0.90", 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(89, "9.9.9", 90, "2.0.89"))
    }

    @Test
    fun buildNumberTakesPrecedenceOverVersionName() {
        // build_number 说“没更新”，即使 versionName 看起来更大。
        assertFalse(VersionComparator.isNewer(90, "3.0.0", 90, "2.0.89"))
        // build_number 说“更新”，即使 versionName 看起来更小。
        assertTrue(VersionComparator.isNewer(91, "1.0.0", 90, "2.0.89"))
    }

    @Test
    fun versionResetTo100WithHigherBuildNumberIsNewer() {
        // 1.0.0(99) 重置版本名后，2.0.97(98) 仍应提示更新；同版本不提示。
        assertTrue(VersionComparator.isNewer(99, "1.0.0", 98, "2.0.97"))
        assertFalse(VersionComparator.isNewer(99, "1.0.0", 99, "1.0.0"))
    }

    @Test
    fun zeroBuildNumberFallsBackToVersionName() {
        assertTrue(VersionComparator.isNewer(0, "2.0.90", 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(0, "2.0.89", 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(0, "2.0.88", 90, "2.0.89"))
    }

    @Test
    fun versionNameComparisonIsNumericNotLexicographic() {
        assertTrue(VersionComparator.isNewer(0, "2.0.100", 0, "2.0.99"))
        assertTrue(VersionComparator.isNewer(0, "2.1", 0, "2.0.99"))
        assertFalse(VersionComparator.isNewer(0, "2.0", 0, "2.0.0"))
    }

    @Test
    fun toleratesPrefixAndSuffix() {
        assertTrue(VersionComparator.isNewer(0, "v2.0.90-beta", 0, "2.0.89"))
        assertEquals(listOf(2L, 0L, 90L), VersionComparator.parseName("V2.0.90+build5"))
    }

    @Test
    fun unparsableNamesNeverUpdate() {
        assertFalse(VersionComparator.isNewer(0, "", 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(0, null, 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(0, "next", 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(0, "2.x.1", 90, "2.0.89"))
        assertFalse(VersionComparator.isNewer(0, "2.0.90", 90, ""))
        assertNull(VersionComparator.parseName("abc"))
    }

    @Test
    fun missingLocalVersionCodeFallsBackToName() {
        assertTrue(VersionComparator.isNewer(91, "2.0.90", 0, "2.0.89"))
        assertFalse(VersionComparator.isNewer(91, "2.0.88", 0, "2.0.89"))
    }
}
