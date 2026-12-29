package com.redcode.im.androidapp.feature.discover

import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Canvas
import android.media.MediaScannerConnection
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import androidx.core.content.FileProvider
import com.redcode.im.androidapp.core.logging.AppLog
import java.io.File
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter

/**
 * 我的二维码“保存图片 / 分享”（011 T049，原型 `contacts.js` `qrView` 的 `ct-qr-save` / `ct-qr-share`）：
 * 把名片卡渲染结果铺到页面底色上导出 PNG；保存走 MediaStore（API 29+ 免权限，`Pictures/Chatly`），
 * API 28 及以下需要 `WRITE_EXTERNAL_STORAGE`（清单里 `maxSdkVersion=28`）；分享经 FileProvider 交给系统分享面板。
 */
object QrCardExport {
    const val RELATIVE_DIR = "Chatly"
    const val SHARE_CACHE_DIR = "qr-share"
    const val MIME = "image/png"

    /** API 28 及以下保存到公共相册需要存储权限。 */
    fun needsStoragePermission(sdkInt: Int = Build.VERSION.SDK_INT): Boolean = sdkInt < Build.VERSION_CODES.Q

    fun fileName(now: LocalDateTime = LocalDateTime.now()): String = "Chatly_QR_${now.format(DateTimeFormatter.ofPattern("yyyyMMdd_HHmmss"))}.png"

    /** 卡片四周留白并铺底色（卡片是圆角，直接导出四角透明，部分相册会显示成黑色）。 */
    fun compose(card: Bitmap, backgroundArgb: Int, paddingPx: Int): Bitmap {
        // GraphicsLayer 导出的可能是硬件位图，不能直接画到软件画布上，先复制成 ARGB_8888。
        val software = card.copy(Bitmap.Config.ARGB_8888, false)
        val out = Bitmap.createBitmap(software.width + paddingPx * 2, software.height + paddingPx * 2, Bitmap.Config.ARGB_8888)
        Canvas(out).apply {
            drawColor(backgroundArgb)
            drawBitmap(software, paddingPx.toFloat(), paddingPx.toFloat(), null)
        }
        return out
    }

    /** 保存到系统相册；成功返回 true。调用方在 API 28 及以下须先取得存储权限。 */
    fun saveToGallery(context: Context, bitmap: Bitmap, name: String = fileName()): Boolean =
        runCatching {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                val resolver = context.contentResolver
                val values =
                    ContentValues().apply {
                        put(MediaStore.MediaColumns.DISPLAY_NAME, name)
                        put(MediaStore.MediaColumns.MIME_TYPE, MIME)
                        put(MediaStore.MediaColumns.RELATIVE_PATH, "${Environment.DIRECTORY_PICTURES}/$RELATIVE_DIR")
                        put(MediaStore.MediaColumns.IS_PENDING, 1)
                    }
                val uri = resolver.insert(MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values) ?: return@runCatching false
                try {
                    val written = resolver.openOutputStream(uri)?.use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) } ?: false
                    check(written) { "compress failed" }
                    values.clear()
                    values.put(MediaStore.MediaColumns.IS_PENDING, 0)
                    resolver.update(uri, values, null, null)
                    true
                } catch (error: Exception) {
                    resolver.delete(uri, null, null)
                    throw error
                }
            } else {
                @Suppress("DEPRECATION")
                val dir = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES), RELATIVE_DIR)
                if (!dir.isDirectory && !dir.mkdirs()) return@runCatching false
                val file = File(dir, name)
                val written = file.outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
                if (written) MediaScannerConnection.scanFile(context, arrayOf(file.absolutePath), arrayOf(MIME), null)
                written
            }
        }.onFailure { AppLog.w("qr", "save qr image failed", it) }.getOrDefault(false)

    /** 写入缓存并打开系统分享面板；失败返回 false。 */
    fun share(context: Context, bitmap: Bitmap, chooserTitle: String): Boolean =
        runCatching {
            val dir = File(context.cacheDir, SHARE_CACHE_DIR).apply { mkdirs() }
            // 每次只保留最新一张。
            dir.listFiles()?.forEach { it.delete() }
            val file = File(dir, fileName())
            file.outputStream().use { check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) { "compress failed" } }
            val uri = FileProvider.getUriForFile(context, "${context.packageName}.fileprovider", file)
            val send =
                Intent(Intent.ACTION_SEND).apply {
                    type = MIME
                    putExtra(Intent.EXTRA_STREAM, uri)
                    addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                }
            context.startActivity(Intent.createChooser(send, chooserTitle).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            true
        }.onFailure { AppLog.w("qr", "share qr image failed", it) }.getOrDefault(false)
}
