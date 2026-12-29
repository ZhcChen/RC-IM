package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.R
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4ProfileModelsTest {
    @Test
    fun nicknameCounterUsesTheViewModelLimit() {
        assertEquals("0/50", v4ProfileNicknameCounter(""))
        assertEquals("5/50", v4ProfileNicknameCounter("Pedro"))
        assertEquals("50/50", v4ProfileNicknameCounter("a".repeat(V4ProfileNicknameMax)))
    }

    @Test
    fun avatarNameFallsBackToDisplayNameWhenNicknameIsBlank() {
        assertEquals("Pedro", v4ProfileAvatarName("Pedro", "Old"))
        assertEquals("Old", v4ProfileAvatarName("", "Old"))
        assertEquals("Old", v4ProfileAvatarName("   ", "Old"))
    }

    @Test
    fun saveAndConfirmLabelsSwitchWhileBusy() {
        assertEquals(R.string.save, v4ProfileSaveLabel(isSaving = false))
        assertEquals(R.string.saving, v4ProfileSaveLabel(isSaving = true))
        assertEquals(R.string.avatar_confirm_upload, v4ProfileAvatarConfirmLabel(isUploading = false))
        assertEquals(R.string.uploading, v4ProfileAvatarConfirmLabel(isUploading = true))
    }

    @Test
    fun avatarIsBusyWhileReadingOrUploading() {
        assertFalse(v4ProfileAvatarBusy(ProfileUiState()))
        assertTrue(v4ProfileAvatarBusy(ProfileUiState(isReadingAvatar = true)))
        assertTrue(v4ProfileAvatarBusy(ProfileUiState(isUploadingAvatar = true)))
    }

    @Test
    fun pageErrorMovesIntoTheConfirmDialogWhileAvatarIsPending() {
        assertEquals("昵称不能为空", v4ProfilePageError(ProfileUiState(errorMessage = "昵称不能为空")))
        assertNull(v4ProfilePageError(ProfileUiState(errorMessage = "上传失败", pendingAvatar = byteArrayOf(1))))
        assertNull(v4ProfilePageError(ProfileUiState()))
    }
}
