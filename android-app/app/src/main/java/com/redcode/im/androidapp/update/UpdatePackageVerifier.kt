package com.redcode.im.androidapp.update

import java.io.File
import java.security.MessageDigest

sealed interface UpdateVerifyResult {
    data object Ok : UpdateVerifyResult

    data object Missing : UpdateVerifyResult

    data object SizeMismatch : UpdateVerifyResult

    data object ChecksumMismatch : UpdateVerifyResult
}

/** 校验安装包大小与 SHA-256（服务端为小写十六进制，这里大小写不敏感，并容忍 `sha256:` 前缀）。 */
object UpdatePackageVerifier {
    fun verify(
        file: File,
        expectedSize: Long?,
        checksum: String,
    ): UpdateVerifyResult {
        if (!file.isFile) return UpdateVerifyResult.Missing
        if (expectedSize != null && expectedSize > 0 && file.length() != expectedSize) {
            return UpdateVerifyResult.SizeMismatch
        }
        val expected = normalizeChecksum(checksum)
        return if (sha256Hex(file) == expected) UpdateVerifyResult.Ok else UpdateVerifyResult.ChecksumMismatch
    }

    fun normalizeChecksum(value: String): String =
        value.trim().removePrefix("sha256:").removePrefix("SHA256:").trim().lowercase()

    fun sha256Hex(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val read = input.read(buffer)
                if (read < 0) break
                digest.update(buffer, 0, read)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }
}
