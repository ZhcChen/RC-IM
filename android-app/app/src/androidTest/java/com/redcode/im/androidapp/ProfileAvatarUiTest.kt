package com.redcode.im.androidapp

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.ProfileScreen
import com.redcode.im.androidapp.feature.settings.ProfileViewModel
import com.redcode.im.androidapp.feature.settings.cropAvatarPayload
import java.io.ByteArrayOutputStream
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class ProfileAvatarUiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test
    fun previewShowsTheSquareCropAndCancelDoesNotUpload() = runBlocking {
        val bitmap = Bitmap.createBitmap(300, 100, Bitmap.Config.ARGB_8888)
        Canvas(bitmap).apply {
            drawColor(Color.RED)
            drawRect(100f, 0f, 200f, 100f, Paint().apply { color = Color.GREEN })
        }
        try {
            val source = ByteArrayOutputStream().use {
                bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)
                it.toByteArray()
            }
            val payload = cropAvatarPayload(source)
            val crop = BitmapFactory.decodeByteArray(payload, 0, payload.size)
            assertEquals(100, crop.width)
            assertEquals(100, crop.height)
            assertTrue(Color.green(crop.getPixel(1, 50)) > 240)
            assertTrue(Color.green(crop.getPixel(98, 50)) > 240)
            crop.recycle()
            val repository = InMemoryAuthRepository().apply { register("avatar-test", "password1", "Avatar") }
            val before = repository.session.value?.user?.avatarObjectKey
            val viewModel = ProfileViewModel(repository)
            viewModel.previewAvatar(payload)
            composeRule.setContent {
                TestAppTheme { ProfileScreen(viewModel, "token", null, {}) }
            }
            composeRule.onNodeWithTag("profile-avatar-preview").assertIsDisplayed()
            captureUiAlignmentEvidence("avatar-preview-fixture")
            assertEquals(before, repository.session.value?.user?.avatarObjectKey)
            composeRule.onNodeWithTag("profile-avatar-cancel").performClick()
            composeRule.onNodeWithTag("profile-avatar-preview").assertDoesNotExist()
            assertEquals(before, repository.session.value?.user?.avatarObjectKey)
        } finally {
            bitmap.recycle()
        }
    }
}
