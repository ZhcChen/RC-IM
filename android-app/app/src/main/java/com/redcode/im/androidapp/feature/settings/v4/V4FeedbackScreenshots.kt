package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.compose.runtime.getValue

import android.content.Context
import android.graphics.BitmapFactory
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.feedback.FeedbackLimits
import com.redcode.im.androidapp.feature.settings.FeedbackScreenshot
import com.redcode.im.androidapp.feature.settings.FeedbackUiState
import com.redcode.im.androidapp.feature.settings.FeedbackViewModel
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** 反馈截图（原型 `st-shots`）：已选缩略图 + 添加格，最多 4 张；系统照片选择器（Android 13+ 原生，旧版本回退文档选择）。 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun V4FeedbackScreenshots(state: FeedbackUiState, viewModel: FeedbackViewModel) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val colors = V4Theme.colors
    val readError = appString(R.string.report_screenshot_read_failed)
    fun accept(uris: List<Uri>) {
        if (uris.isEmpty()) return
        scope.launch {
            runCatchingCancellable { uris.take(FeedbackLimits.MAX_SCREENSHOTS).map { readFeedbackScreenshot(context, it) } }
                .onSuccess(viewModel::addScreenshots)
                .onFailure { if (it is kotlinx.coroutines.CancellationException) throw it else viewModel.showError(readError) }
        }
    }
    val multiPicker = rememberLauncherForActivityResult(ActivityResultContracts.PickMultipleVisualMedia(FeedbackLimits.MAX_SCREENSHOTS)) { accept(it) }
    val singlePicker = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri -> accept(listOfNotNull(uri)) }
    val request = PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)

    Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp)) {
        Text(
            appString(R.string.v4_019s_feedback_screenshots, FeedbackLimits.MAX_SCREENSHOTS),
            style = V4Theme.typography.sm,
            color = colors.textSecondary,
            modifier = Modifier.padding(start = 16.dp, bottom = 8.dp),
        )
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            state.screenshots.forEachIndexed { index, shot ->
                V4FeedbackShotThumb(shot, enabled = !state.isSubmitting, index = index, onRemove = { viewModel.removeScreenshot(shot.id) })
            }
            if (state.canAddScreenshot) {
                Box(
                    Modifier
                        .size(72.dp)
                        .clip(RoundedCornerShape(10.dp))
                        .background(colors.sectionBackground)
                        .clickable {
                            if (FeedbackLimits.MAX_SCREENSHOTS - state.screenshots.size > 1) multiPicker.launch(request) else singlePicker.launch(request)
                        }
                        .testTag("feedback-screenshot-add"),
                    contentAlignment = Alignment.Center,
                ) {
                    V4Icon(R.drawable.v4_ic_image_plus, contentDescription = appString(R.string.v4_019s_feedback_add_screenshot), tint = colors.accent)
                }
            }
        }
    }
}

@Composable
private fun V4FeedbackShotThumb(shot: FeedbackScreenshot, enabled: Boolean, index: Int, onRemove: () -> Unit) {
    val colors = V4Theme.colors
    val bitmapState by
        androidx.compose.runtime.produceState<androidx.compose.ui.graphics.ImageBitmap?>(initialValue = null, shot.id) {
            value =
                withContext(Dispatchers.IO) {
                    runCatching {
                        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                        BitmapFactory.decodeByteArray(shot.bytes, 0, shot.bytes.size, bounds)
                        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return@runCatching null
                        var sample = 1
                        while (bounds.outWidth / sample > 256 || bounds.outHeight / sample > 256) sample *= 2
                        BitmapFactory.decodeByteArray(shot.bytes, 0, shot.bytes.size, BitmapFactory.Options().apply { inSampleSize = sample })?.asImageBitmap()
                    }.getOrNull()
                }
        }
    val bitmap = bitmapState
    Box(Modifier.size(72.dp).testTag("feedback-screenshot-$index")) {
        Box(Modifier.fillMaxSize().clip(RoundedCornerShape(10.dp)).background(colors.sectionBackground)) {
            if (bitmap != null) Image(bitmap, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.fillMaxSize())
        }
        if (enabled) {
            Box(
                Modifier
                    .align(Alignment.TopEnd)
                    .padding(3.dp)
                    .size(20.dp)
                    .background(colors.text.copy(alpha = 0.6f), CircleShape)
                    .clickable(onClick = onRemove)
                    .testTag("feedback-screenshot-remove-$index"),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(R.drawable.v4_ic_close, contentDescription = appString(R.string.v4_019s_feedback_remove_screenshot), size = 12.dp, tint = colors.bg)
            }
        }
    }
}

private suspend fun readFeedbackScreenshot(context: Context, uri: Uri): FeedbackScreenshot =
    withContext(Dispatchers.IO) {
        val resolver = context.contentResolver
        val mime = resolver.getType(uri)?.takeIf { it.startsWith("image/") } ?: "image/jpeg"
        val name =
            resolver.query(uri, null, null, null, null)?.use { cursor ->
                val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (cursor.moveToFirst() && index >= 0) cursor.getString(index) else null
            } ?: "screenshot"
        val bytes = resolver.openInputStream(uri)?.use { readBounded(it, MAX_SCREENSHOT_BYTES) } ?: error("read failed")
        FeedbackScreenshot(fileName = name, contentType = mime, bytes = bytes)
    }

private const val MAX_SCREENSHOT_BYTES = 16 * 1024 * 1024

private fun readBounded(input: java.io.InputStream, maxBytes: Int): ByteArray {
    val out = java.io.ByteArrayOutputStream()
    val buffer = ByteArray(16 * 1024)
    var total = 0
    while (true) {
        val read = input.read(buffer)
        if (read < 0) break
        total += read
        check(total <= maxBytes) { "screenshot too large" }
        out.write(buffer, 0, read)
    }
    return out.toByteArray()
}
