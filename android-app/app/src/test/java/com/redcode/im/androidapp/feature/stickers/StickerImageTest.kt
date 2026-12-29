package com.redcode.im.androidapp.feature.stickers

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.redCodeDefaultStickerPacks
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class StickerImageTest {
    @Test
    fun defaultPackHasNoHardcodedChineseAndEveryItemHasLocalizedResource() {
        val pack = redCodeDefaultStickerPacks.single()
        val cjk = Regex("[\\u4e00-\\u9fff]")
        assertTrue(!cjk.containsMatchIn(pack.name))
        pack.items.forEach { item ->
            assertTrue("label ${item.label}", !cjk.containsMatchIn(item.label))
            assertNotNull("missing string for ${item.id}", DefaultStickerText.itemLabelRes(item.id))
        }
        assertEquals(R.string.sticker_pack_default, DefaultStickerText.packNameRes(pack.id))
    }

    @Test
    fun serverPacksKeepTheirOwnNames() {
        assertNull(DefaultStickerText.packNameRes("pack-from-server"))
        assertNull(DefaultStickerText.itemLabelRes("item-from-server"))
    }

    @Test
    fun onlyHttpUrlsAreLoadedAsImages() {
        assertEquals("https://cdn.example/a.png", StickerItem("a", "A", imageUrl = " https://cdn.example/a.png ").displayImageUrl())
        assertNull(StickerItem("b", "B", imageUrl = "file:///etc/passwd").displayImageUrl())
        assertNull(StickerItem("c", "C", imageObjectKey = "emoji-items/c.gif").displayImageUrl())
        assertNull(StickerItem("d", "D", imageUrl = "").displayImageUrl())
    }

    @Test
    fun cacheLoadsOnceEvictsOldestAndDoesNotCacheFailures() =
        runBlocking {
            var fetches = 0
            var failNext = false
            val cache =
                StickerBitmapCache<String>(
                    maxEntries = 2,
                    fetch = { url ->
                        fetches++
                        if (failNext) {
                            failNext = false
                            error("network down")
                        }
                        url.toByteArray()
                    },
                    decode = { bytes -> bytes.decodeToString().takeIf { it != "bad" } },
                )
            assertEquals("u1", cache.load("u1"))
            assertEquals("u1", cache.load("u1"))
            assertEquals(1, fetches)

            failNext = true
            assertNull(cache.load("u2"))
            assertEquals(0, cache.size().minus(1)) // 失败不入缓存
            assertEquals("u2", cache.load("u2"))
            assertEquals("u3", cache.load("u3")) // 触发淘汰 u1
            assertEquals(2, cache.size())
            val before = fetches
            cache.load("u1")
            assertEquals(before + 1, fetches)

            val corrupt = StickerBitmapCache<String>(fetch = { "bad".toByteArray() }, decode = { it.decodeToString().takeIf { s -> s != "bad" } })
            assertNull(corrupt.load("x"))
            assertEquals(0, corrupt.size())
        }

    private class FakeResolver(private val urls: ArrayDeque<String?>) : StickerUrlResolver {
        val calls = mutableListOf<Pair<String, Boolean>>()

        override suspend fun resolve(objectKey: String, forceRefresh: Boolean): String? {
            calls += objectKey to forceRefresh
            return urls.removeFirstOrNull()
        }
    }

    private fun keyItem() = StickerItem("k", "K", imageObjectKey = "emoji-items/k.png", imageUrl = "https://stale.example/k.png")

    @Test
    fun refPrefersObjectKeyAndFallsBackToImageUrl() {
        assertEquals("key:emoji-items/k.png", keyItem().displayImageRef())
        assertEquals("url:https://cdn.example/a.png", StickerItem("a", "A", imageUrl = "https://cdn.example/a.png").displayImageRef())
        assertNull(StickerItem("n", "N").displayImageRef())
    }

    @Test
    fun keyRefResolvesSignedUrlThenFetches() =
        runBlocking {
            val resolver = FakeResolver(ArrayDeque(listOf("https://signed/1")))
            val gets = mutableListOf<String>()
            val fetcher = StickerImageFetcher({ resolver }, { gets += it; "img".toByteArray() })
            assertEquals("img", fetcher.fetch(keyItem().displayImageRef()!!).decodeToString())
            assertEquals(listOf("https://signed/1"), gets)
            assertEquals(listOf("emoji-items/k.png" to false), resolver.calls)
        }

    @Test
    fun forbiddenTriggersOneResignedRetry() =
        runBlocking {
            val resolver = FakeResolver(ArrayDeque(listOf("https://signed/old", "https://signed/new")))
            val gets = mutableListOf<String>()
            val fetcher =
                StickerImageFetcher({ resolver }, { url ->
                    gets += url
                    if (url.endsWith("old")) throw StickerHttpException(403)
                    "ok".toByteArray()
                })
            assertEquals("ok", fetcher.fetch("key:emoji-items/k.png").decodeToString())
            assertEquals(listOf("https://signed/old", "https://signed/new"), gets)
            assertEquals(listOf(false, true), resolver.calls.map { it.second })
        }

    @Test
    fun retryHappensOnlyOnceAndNonAuthErrorsDoNotRetry() =
        runBlocking {
            val resolver = FakeResolver(ArrayDeque(listOf("https://s/1", "https://s/2", "https://s/3")))
            var gets = 0
            val always403 = StickerImageFetcher({ resolver }, { gets++; throw StickerHttpException(403) })
            assertTrue(runCatching { always403.fetch("key:a") }.exceptionOrNull() is StickerHttpException)
            assertEquals(2, gets)

            val resolver2 = FakeResolver(ArrayDeque(listOf("https://s/1", "https://s/2")))
            var gets2 = 0
            val notFound = StickerImageFetcher({ resolver2 }, { gets2++; throw StickerHttpException(404) })
            assertTrue(runCatching { notFound.fetch("key:a") }.isFailure)
            assertEquals(1, gets2)
        }

    @Test
    fun resolveFailureFallsBackToLabelThroughCache() =
        runBlocking {
            val resolver = FakeResolver(ArrayDeque<String?>(listOf(null)))
            var gets = 0
            val fetcher = StickerImageFetcher({ resolver }, { gets++; "x".toByteArray() })
            val cache = StickerBitmapCache<String>(fetch = fetcher::fetch, decode = { it.decodeToString() })
            assertNull(cache.load("key:a")) // null -> 调用方显示文字标签
            assertEquals(0, gets)
            assertEquals(0, cache.size())
        }

    @Test
    fun cacheHitDoesNotResolveAgainAndUrlRefSkipsResolver() =
        runBlocking {
            val resolver = FakeResolver(ArrayDeque(listOf("https://signed/1", "https://signed/2")))
            val gets = mutableListOf<String>()
            val fetcher = StickerImageFetcher({ resolver }, { gets += it; "b".toByteArray() })
            val cache = StickerBitmapCache<String>(fetch = fetcher::fetch, decode = { it.decodeToString() })
            cache.load("key:a")
            cache.load("key:a")
            assertEquals(1, resolver.calls.size)
            assertEquals(1, gets.size)

            cache.load("url:https://cdn.example/a.png")
            assertEquals(1, resolver.calls.size) // 无 key 不换签名
            assertEquals("https://cdn.example/a.png", gets.last())
        }

    @Test
    fun missingResolverFailsKeyRef() =
        runBlocking {
            val fetcher = StickerImageFetcher({ null }, { ByteArray(0) })
            assertTrue(runCatching { fetcher.fetch("key:a") }.isFailure)
        }

    @Test
    fun concurrentLoadsForSameKeyCoalesceIntoSingleFetch() =
        runBlocking {
            var fetches = 0
            val cache =
                StickerBitmapCache<String>(
                    fetch = { url ->
                        fetches++
                        delay(30)
                        url.toByteArray()
                    },
                    decode = { it.decodeToString() },
                )
            val results = (1..5).map { async { cache.load("key:same") } }.awaitAll()
            assertEquals(1, fetches)
            assertEquals(List(5) { "key:same" }, results)
        }
}
