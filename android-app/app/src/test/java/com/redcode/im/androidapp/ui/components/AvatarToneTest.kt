package com.redcode.im.androidapp.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class AvatarToneTest {
    @Test
    fun avatarToneColor_isStableForSameSeed() {
        assertEquals(avatarToneColor("user-1"), avatarToneColor("user-1"))
        assertEquals(avatarToneColor("room-general"), avatarToneColor("room-general"))
    }

    @Test
    fun avatarToneColor_alwaysReturnsFromSolidPalette() {
        val palette = avatarTonePalette
        val seeds = listOf("user-1", "user-2", "room-general", "room-favorite", "u1", "u2", "u3", "u4")

        seeds.forEach { seed ->
            assertTrue(avatarToneColor(seed) in palette)
        }
    }
}
