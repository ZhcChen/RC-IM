package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.emoji.EmojiAPIEndpoint
import com.redcode.im.androidapp.data.emoji.EmojiRemoteDataSource
import com.redcode.im.androidapp.data.emoji.RemoteEmojiRepository
import com.redcode.im.androidapp.data.media.FileResourceCache
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertFalse
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class EmojiRepositoryTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    @Test
    fun emojiEndpoint_buildsDownloadUrlWithEncodedObjectKeyAndBoundedExpiry() {
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/download-url?object_key=emoji-items%2Fsmile+one.gif&expires_in_seconds=60",
            EmojiAPIEndpoint.downloadUrl("emoji-items/smile one.gif", expiresInSeconds = 1).url(RedCodeEnvironment.localEmulator()),
        )
    }

    @Test
    fun emojiEndpoint_buildsStoreSearchAndMutationUrls() {
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/available",
            EmojiAPIEndpoint.availablePacks.url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/search?keyword=hello",
            EmojiAPIEndpoint.searchPacks("hello").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/pack-1/add",
            EmojiAPIEndpoint.addPack("pack-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/suites/suite-1/add",
            EmojiAPIEndpoint.addSuite("suite-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/pack-1/remove",
            EmojiAPIEndpoint.removePack("pack-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/emoji-packs/suites/suite-1/packs",
            EmojiAPIEndpoint.suitePacks("suite-1").url(RedCodeEnvironment.localEmulator()),
        )
    }

    @Test
    fun loadStickerPacks_returnsRemotePacksWithItems() =
        runTest {
            val remote =
                FakeEmojiRemoteDataSource(
                    packs =
                        listOf(
                            StickerPack(
                                id = "pack-1",
                                name = "常用",
                                items =
                                    listOf(
                                        StickerItem(id = "sticker-1", label = "OK", imageObjectKey = "emoji-items/ok.gif"),
                                    ),
                            ),
                        ),
                )
            val repository = repository(remote)

            val packs = repository.loadStickerPacks()

            assertEquals("pack-1", packs.single().id)
            assertEquals("sticker-1", packs.single().items.single().id)
            assertEquals(listOf("access-token"), remote.tokens)
        }

    @Test
    fun fetchAvailablePacks_marksUserPacksAsAdded() =
        runTest {
            val remote =
                FakeEmojiRemoteDataSource(
                    packs =
                        listOf(
                            StickerPack(id = "pack-1", name = "已添加", items = emptyList()),
                        ),
                    available =
                        listOf(
                            StickerPack(id = "pack-1", name = "已添加", items = emptyList()),
                            StickerPack(id = "pack-2", name = "未添加", items = emptyList()),
                        ),
                )
            val repository = repository(remote)

            val available = repository.fetchAvailablePacks()

            assertTrue(available.first { it.id == "pack-1" }.isAdded)
            assertFalse(available.first { it.id == "pack-2" }.isAdded)
        }

    @Test
    fun searchAndMutations_useRemoteEndpointsWithToken() =
        runTest {
            val remote =
                FakeEmojiRemoteDataSource(
                    available =
                        listOf(
                            StickerPack(id = "pack-1", name = "RedCode", items = emptyList()),
                        ),
                )
            val repository = repository(remote)

            val searched = repository.searchAvailablePacks("RedCode")
            repository.addPack("pack-1", isSuite = false)
            repository.addPack("suite-1", isSuite = true)
            repository.removePack("pack-1")

            assertEquals("pack-1", searched.single().id)
            assertEquals("RedCode", remote.lastSearchKeyword)
            assertEquals(listOf("pack-1"), remote.addedPackIds)
            assertEquals(listOf("suite-1"), remote.addedSuiteIds)
            assertEquals(listOf("pack-1"), remote.removedPackIds)
            assertTrue(remote.tokens.isNotEmpty())
            assertTrue(remote.tokens.all { it == "access-token" })
        }

    @Test
    fun prepareStickerUpload_downloadsAndReusesFileCache() =
        runTest {
            val remote = FakeEmojiRemoteDataSource(bytes = "gif-bytes".encodeToByteArray())
            val repository = repository(remote)
            val sticker = StickerItem(id = "ok", label = "OK", imageObjectKey = "emoji-items/ok.gif")

            val first = repository.prepareStickerUpload(sticker)
            val second = repository.prepareStickerUpload(sticker)

            assertEquals("ok.gif", first?.fileName)
            assertEquals("image/gif", first?.mime)
            assertArrayEquals("gif-bytes".encodeToByteArray(), first?.bytes)
            assertArrayEquals(first?.bytes, second?.bytes)
            assertEquals(1, remote.downloadUrlRequests)
            assertEquals(1, remote.downloadRequests)
        }

    @Test
    fun prepareStickerUpload_ignoresImageUrlOnlySticker() =
        runTest {
            val remote = FakeEmojiRemoteDataSource(bytes = "gif-bytes".encodeToByteArray())
            val repository = repository(remote)
            val sticker = StickerItem(id = "ok", label = "OK", imageUrl = "https://asset.example/ok.gif")

            val upload = repository.prepareStickerUpload(sticker)

            assertEquals(null, upload)
            assertEquals(0, remote.downloadUrlRequests)
            assertEquals(0, remote.downloadRequests)
        }

    @Test
    fun clearLocalState_removesCachedEmojiFiles() =
        runTest {
            val remote = FakeEmojiRemoteDataSource(bytes = "gif-bytes".encodeToByteArray())
            val repository = repository(remote)
            val sticker = StickerItem(id = "ok", label = "OK", imageObjectKey = "emoji-items/ok.gif")
            repository.prepareStickerUpload(sticker)

            repository.clearLocalState()

            assertTrue(temporaryFolder.root.walkTopDown().filter { it.isFile }.none())
        }

    private fun repository(remote: FakeEmojiRemoteDataSource): RemoteEmojiRepository =
        RemoteEmojiRepository(
            remoteDataSource = remote,
            session =
                MutableStateFlow(
                    AuthSession(
                        user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
                        tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
                    ),
                ),
            cache = FileResourceCache(temporaryFolder.newFolder("emoji")),
        )

    @Test
    fun resolveStickerImageUrl_cachesByKeyUntilTtlAndForceRefreshBypasses() =
        runTest {
            val remote = FakeEmojiRemoteDataSource()
            var now = 1_000L
            val repository = repositoryWithClock(remote) { now }

            assertEquals("https://example.test/k1", repository.resolveStickerImageUrl("k1"))
            assertEquals("https://example.test/k1", repository.resolveStickerImageUrl("k1"))
            assertEquals(1, remote.downloadUrlRequests)

            repository.resolveStickerImageUrl("k2")
            assertEquals(2, remote.downloadUrlRequests)

            repository.resolveStickerImageUrl("k1", forceRefresh = true)
            assertEquals(3, remote.downloadUrlRequests)

            now += 31 * 60 * 1000L // 超过 30 分钟 TTL
            repository.resolveStickerImageUrl("k1")
            assertEquals(4, remote.downloadUrlRequests)
        }

    private fun repositoryWithClock(remote: FakeEmojiRemoteDataSource, now: () -> Long) =
        RemoteEmojiRepository(
            remoteDataSource = remote,
            session =
                MutableStateFlow(
                    AuthSession(
                        user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
                        tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
                    ),
                ),
            cache = FileResourceCache(temporaryFolder.newFolder("emoji-clock")),
            nowMillis = now,
        )

    private class FakeEmojiRemoteDataSource(
        private val packs: List<StickerPack> = emptyList(),
        private val available: List<StickerPack> = emptyList(),
        private val bytes: ByteArray = ByteArray(0),
    ) : EmojiRemoteDataSource {
        val tokens = mutableListOf<String>()
        val addedPackIds = mutableListOf<String>()
        val addedSuiteIds = mutableListOf<String>()
        val removedPackIds = mutableListOf<String>()
        var lastSearchKeyword: String? = null
        var downloadUrlRequests = 0
        var downloadRequests = 0

        override suspend fun fetchMyPacks(token: String): List<StickerPack> {
            tokens += token
            return packs
        }

        override suspend fun fetchAvailablePacks(token: String): List<StickerPack> {
            tokens += token
            return available
        }

        override suspend fun searchPacks(token: String, keyword: String): List<StickerPack> {
            tokens += token
            lastSearchKeyword = keyword
            return available.filter { it.name.contains(keyword, ignoreCase = true) }
        }

        override suspend fun addUserPack(token: String, packId: String) {
            tokens += token
            addedPackIds += packId
        }

        override suspend fun addUserSuite(token: String, suiteId: String) {
            tokens += token
            addedSuiteIds += suiteId
        }

        override suspend fun removeUserPack(token: String, packId: String) {
            tokens += token
            removedPackIds += packId
        }

        override suspend fun fetchDownloadUrl(objectKey: String, token: String, expiresInSeconds: Int): String? {
            tokens += token
            downloadUrlRequests += 1
            return "https://example.test/$objectKey"
        }

        override suspend fun downloadBytes(url: String, maxBytes: Long): ByteArray {
            downloadRequests += 1
            assertEquals(EmojiRemoteDataSource.MAX_STICKER_DOWNLOAD_BYTES, maxBytes)
            return bytes
        }
    }
}
