package com.redcode.im.androidapp

import org.junit.Assert.assertEquals
import org.junit.Test

class StickerRouteDepthsTest {
    @Test
    fun stickerPagesStackAboveChatOrSettings() {
        // 聊天页（depth 1）里从贴纸面板打开“我的贴纸”：必须更深，否则被当成同级换页、聊天页被释放（返回后空白）。
        assertEquals(StickerRouteDepths(stickers = 2, store = 3, pack = 4), stickerRouteDepths(parentOpen = true, stickersOpen = true, storeOpen = true))
        assertEquals(2, stickerRouteDepths(parentOpen = true, stickersOpen = true, storeOpen = false).stickers)
        // 我的贴纸 → 贴纸包详情。
        assertEquals(3, stickerRouteDepths(parentOpen = true, stickersOpen = true, storeOpen = false).pack)
    }

    @Test
    fun withoutParentKeepsPreviousDepths() {
        assertEquals(StickerRouteDepths(stickers = 1, store = 2, pack = 3), stickerRouteDepths(parentOpen = false, stickersOpen = true, storeOpen = true))
        assertEquals(1, stickerRouteDepths(parentOpen = false, stickersOpen = false, storeOpen = true).store)
        assertEquals(1, stickerRouteDepths(parentOpen = false, stickersOpen = false, storeOpen = false).pack)
    }

    @Test
    fun eachStepIsDeeperThanItsParent() {
        for (parent in listOf(false, true)) {
            val depths = stickerRouteDepths(parentOpen = parent, stickersOpen = true, storeOpen = true)
            val parentDepth = if (parent) 1 else 0
            assert(depths.stickers > parentDepth && depths.store > depths.stickers && depths.pack > depths.store)
        }
    }
}
