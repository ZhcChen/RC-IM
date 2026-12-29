package com.redcode.im.androidapp.update

import java.io.File
import java.io.IOException
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

class UpdateStorageException(message: String, cause: Throwable? = null) : IOException(message, cause)

/** `<root>/<versionCode>/app.apk`，下载先写 `app.apk.part`，校验通过后原子改名。 */
class UpdateFiles(private val root: File) {
    fun directory(versionCode: Long): File = File(root, versionCode.toString())

    fun apk(versionCode: Long): File = File(directory(versionCode), APK_NAME)

    fun part(versionCode: Long): File = File(directory(versionCode), "$APK_NAME.part")

    fun prepare(versionCode: Long) {
        val dir = directory(versionCode)
        if (!dir.isDirectory && !dir.mkdirs() && !dir.isDirectory) {
            throw UpdateStorageException(AppText.string(R.string.g4_update_cannot_create_dir))
        }
    }

    /** 原子改名（同目录同文件系统上 renameTo 即 rename(2)，会覆盖已有目标）。minSdk 24 无法用 java.nio.file.Files。 */
    fun commit(
        part: File,
        apk: File,
    ) {
        if (part.renameTo(apk)) return
        // 个别文件系统不允许覆盖：先删除旧目标再改名。
        if (apk.exists() && !apk.delete()) throw UpdateStorageException(AppText.string(R.string.g4_update_cannot_replace_package))
        if (!part.renameTo(apk)) throw UpdateStorageException(AppText.string(R.string.g4_update_cannot_save_package))
    }

    fun delete(versionCode: Long) {
        directory(versionCode).deleteRecursively()
    }

    /** 清理其它版本的残留目录；[keep] 为空则清空整个 updates 目录。 */
    fun cleanupExcept(keep: Long?) {
        root.listFiles()?.forEach { child ->
            if (keep == null || child.name != keep.toString()) child.deleteRecursively()
        }
    }

    companion object {
        const val APK_NAME = "app.apk"
    }
}
