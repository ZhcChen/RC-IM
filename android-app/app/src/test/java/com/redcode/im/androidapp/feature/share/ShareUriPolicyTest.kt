package com.redcode.im.androidapp.feature.share

import com.redcode.im.androidapp.feature.share.ShareUriPolicy.Rejection
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** 审查 #1：分享接收只收外部应用的 content Uri，拒绝 file:// 与本应用自己的 provider（防混淆代理外发私有文件）。 */
class ShareUriPolicyTest {
    private val own = "com.imchatly.redcodeim"

    private fun check(
        scheme: String?,
        authority: String?,
        providerPackage: String? = null,
        readable: Boolean = true,
    ) = ShareUriPolicy.check(scheme, authority, own, providerPackage, readable)

    @Test
    fun rejectsFileAndNonContentSchemes() {
        // file:///data/data/<pkg>/databases|shared_prefs 等私有文件。
        assertEquals(Rejection.NotContent, check("file", null))
        assertEquals(Rejection.NotContent, check("FILE", ""))
        assertEquals(Rejection.NotContent, check("http", "example.com"))
        assertEquals(Rejection.NotContent, check(null, "com.example.provider"))
    }

    @Test
    fun rejectsOwnProviders() {
        // FileProvider 暴露了 cache 下的诊断日志等目录。
        assertEquals(Rejection.OwnProvider, check("content", "$own.fileprovider"))
        assertEquals(Rejection.OwnProvider, check("content", own))
        assertEquals(Rejection.OwnProvider, check("content", "$own.androidx-startup"))
        // 大小写与多用户前缀（content://0@authority/...）不能绕过。
        assertEquals(Rejection.OwnProvider, check("content", "0@$own.fileprovider"))
        assertEquals(Rejection.OwnProvider, check("Content", "${own.uppercase()}.FileProvider"))
        // authority 不以包名开头、但系统解析出 provider 属于本应用。
        assertEquals(Rejection.OwnProvider, check("content", "some.other.authority", providerPackage = own))
    }

    @Test
    fun rejectsMissingAuthorityAndUnreadable() {
        assertEquals(Rejection.MissingAuthority, check("content", null))
        assertEquals(Rejection.MissingAuthority, check("content", "0@"))
        assertEquals(Rejection.NoReadPermission, check("content", "com.android.providers.media.documents", readable = false))
    }

    @Test
    fun acceptsExternalReadableContent() {
        assertNull(check("content", "media", providerPackage = "com.android.providers.media"))
        assertNull(check("content", "com.google.android.apps.photos.contentprovider"))
        // 前缀相似但不是本包（com.imchatly.redcodeimx）不误伤。
        assertNull(check("content", "${own}x.provider"))
    }
}

/** 审查 #9：确认后的分享超过 TTL 未被取走即作废；会话结束清空。 */
class PendingShareStoreTest {
    private var now = 1_000_000L
    private val payload = SharePayload(text = "hola", uris = emptyList(), mimeType = "text/plain")

    @After
    fun tearDown() {
        PendingShareStore.clear()
        PendingShareStore.clock = { android.os.SystemClock.elapsedRealtime() }
    }

    @Test
    fun takeWithinTtlReturnsOnce() {
        PendingShareStore.clock = { now }
        PendingShareStore.put("room-1", payload)
        assertNull(PendingShareStore.take("room-2"))
        now += 500
        assertEquals(payload, PendingShareStore.take("room-1"))
        assertNull(PendingShareStore.take("room-1"))
    }

    @Test
    fun expiredEntryIsDropped() {
        PendingShareStore.clock = { now }
        PendingShareStore.put("room-1", payload)
        now += PendingShareStore.TTL_MILLIS + 1
        assertNull(PendingShareStore.take("room-1"))
        assertNull(PendingShareStore.pending.value)
    }

    @Test
    fun clearDropsPending() {
        PendingShareStore.clock = { now }
        PendingShareStore.put("room-1", payload)
        PendingShareStore.clear()
        assertNull(PendingShareStore.take("room-1"))
    }
}
