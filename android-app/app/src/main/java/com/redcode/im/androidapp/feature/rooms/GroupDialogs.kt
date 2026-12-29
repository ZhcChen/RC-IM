package com.redcode.im.androidapp.feature.rooms

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.feature.contacts.v4.V4Field
import com.redcode.im.androidapp.feature.rooms.v4.V4GmFormAlert
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

// 群组模块的 v4 弹窗与工具（011 T031）：解散群确认与相册图片读取。弹窗放在独立窗口（V4OverlayHost），
// 调用位置不限于页面根 Box。

/** 解散群聊确认（v3-group-dissolve 同规则）：不可撤销，需输入群名称确认后才可解散。 */
@Composable
internal fun GroupDissolveDialog(
    roomName: String,
    onConfirm: () -> Unit,
    onDismiss: () -> Unit,
) {
    key(roomName) {
        var typed by remember { mutableStateOf("") }
        var confirmed by remember { mutableStateOf(false) }
        val matches = dissolveConfirmationMatches(typed, roomName)
        V4OverlayHost(onDismissed = { if (confirmed) onConfirm() else onDismiss() }) { visible, dismiss ->
            V4GmFormAlert(
                visible = visible,
                title = AppText.string(R.string.g2_dissolve_title, roomName),
                text = appString(R.string.g2_dissolve_body),
                confirmLabel = appString(R.string.g2_confirm_dissolve),
                danger = true,
                confirmEnabled = matches,
                confirmTag = "group-dissolve-confirm",
                onConfirm = {
                    if (matches) {
                        confirmed = true
                        dismiss()
                    }
                },
                onDismiss = dismiss,
            ) {
                V4Field(typed, { typed = it }, placeholder = appString(R.string.g2_enter_group_name), fieldTag = "group-dissolve-name-input")
            }
        }
    }
}

internal suspend fun readImage(context: Context, uri: Uri): AttachmentUploadPayload =
    withContext(Dispatchers.IO) {
        val resolver = context.contentResolver
        val mime = resolver.getType(uri)
        val name =
            resolver.query(uri, null, null, null, null)?.use { cursor ->
                val nameIndex = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (cursor.moveToFirst() && nameIndex >= 0) cursor.getString(nameIndex) else null
            } ?: uri.lastPathSegment?.substringAfterLast('/') ?: "image.png"
        val bytes = resolver.openInputStream(uri)?.use { readBoundedBytes(it, MAX_PICKED_IMAGE_BYTES) } ?: error("Unable to read image")
        AttachmentUploadPayload(
            bytes = bytes,
            fileName = name,
            mime = mime ?: "image/png",
            size = bytes.size.toLong(),
        )
    }

private const val MAX_PICKED_IMAGE_BYTES = 16 * 1024 * 1024

private fun readBoundedBytes(input: java.io.InputStream, maxBytes: Int): ByteArray {
    val out = java.io.ByteArrayOutputStream()
    val buffer = ByteArray(16 * 1024)
    var total = 0
    while (true) {
        val read = input.read(buffer)
        if (read < 0) break
        total += read
        check(total <= maxBytes) { "Image exceeds $maxBytes bytes" }
        out.write(buffer, 0, read)
    }
    return out.toByteArray()
}
