package com.redcode.im.androidapp.feature.stickers

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4StickerModelsTest {
    private fun pack(id: String, items: Int = 0, description: String? = null, added: Boolean = false) =
        StickerPack(id = id, name = id, items = List(items) { StickerItem("$id-$it", "s$it") }, description = description, isAdded = added)

    @Test
    fun listPhaseShowsLoadingOnlyWithoutContent() {
        assertEquals(V4StickerListPhase.Loading, v4StickerListPhase(isLoading = true, isEmpty = true))
        assertEquals(V4StickerListPhase.Content, v4StickerListPhase(isLoading = true, isEmpty = false))
        assertEquals(V4StickerListPhase.Empty, v4StickerListPhase(isLoading = false, isEmpty = true))
        assertEquals(V4StickerListPhase.Content, v4StickerListPhase(isLoading = false, isEmpty = false))
    }

    @Test
    fun storeHidesEmptyStateBehindErrors() {
        assertNull(v4StickerStorePhase(isLoading = false, isEmpty = true, errorMessage = "加载失败"))
        assertEquals(V4StickerListPhase.Empty, v4StickerStorePhase(isLoading = false, isEmpty = true, errorMessage = null))
        assertEquals(V4StickerListPhase.Loading, v4StickerStorePhase(isLoading = true, isEmpty = true, errorMessage = "x"))
        assertEquals(V4StickerListPhase.Content, v4StickerStorePhase(isLoading = false, isEmpty = false, errorMessage = "x"))
    }

    @Test
    fun storeEmptyDistinguishesCatalogueAndSearch() {
        assertEquals(
            V4StickerEmpty(R.drawable.v4_ic_sticker, R.string.sticker_catalogue_empty, R.string.sticker_catalogue_empty_hint),
            v4StickerStoreEmpty(" "),
        )
        assertEquals(
            V4StickerEmpty(R.drawable.v4_ic_search, R.string.no_matching_sticker_packs, R.string.try_another_keyword),
            v4StickerStoreEmpty("cat"),
        )
    }

    @Test
    fun rowActionsKeepV3TagsAndBusyState() {
        val mine = v4MyStickerAction(pack("p1", added = true), removingIds = setOf("p1"))
        assertEquals(V4StickerRowAction(add = false, busy = true, tag = "my-sticker-remove-p1"), mine)
        assertEquals(V4StickerRowAction(add = true, busy = false, tag = "sticker-pack-add-p2"), v4StoreStickerAction(pack("p2"), emptySet()))
        assertEquals(V4StickerRowAction(add = false, busy = true, tag = "sticker-pack-remove-p3"), v4StoreStickerAction(pack("p3", added = true), setOf("p3")))
        assertEquals(R.string.add, v4StickerActionLabel(V4StickerRowAction(true, false, "")))
        assertEquals(R.string.remove, v4StickerActionLabel(V4StickerRowAction(false, false, "")))
    }

    @Test
    fun subtitlesPreferCountForMineAndDescriptionForStore() {
        assertEquals(V4StickerSubtitle.Count(R.string.sticker_added_count, 3), v4MyStickerSubtitle(pack("a", items = 3, description = "d")))
        assertEquals(V4StickerSubtitle.Raw("d"), v4MyStickerSubtitle(pack("a", description = "d")))
        assertNull(v4MyStickerSubtitle(pack("a", description = " ")))
        assertEquals(V4StickerSubtitle.Raw("d"), v4StoreStickerSubtitle(pack("b", items = 2, description = "d")))
        assertEquals(V4StickerSubtitle.Count(R.string.sticker_count, 2), v4StoreStickerSubtitle(pack("b", items = 2)))
        assertNull(v4StoreStickerSubtitle(pack("b")))
    }

    @Test
    fun detailPhaseAndActionLabels() {
        assertEquals(V4StickerDetailPhase.Loading, v4StickerDetailPhase(isLoading = true, hasPack = false))
        assertEquals(V4StickerDetailPhase.Missing, v4StickerDetailPhase(isLoading = false, hasPack = false))
        assertEquals(V4StickerDetailPhase.Content, v4StickerDetailPhase(isLoading = true, hasPack = true))
        assertEquals(R.string.remove_sticker_pack, v4StickerDetailActionLabel(isAdded = true, isMutating = false))
        assertEquals(R.string.processing, v4StickerDetailActionLabel(isAdded = true, isMutating = true))
        assertEquals(R.string.add_sticker_pack, v4StickerDetailActionLabel(isAdded = false, isMutating = false))
        assertEquals(R.string.downloading, v4StickerDetailActionLabel(isAdded = false, isMutating = true))
    }

    @Test
    fun gridRowsPadTheLastRowToFourColumns() {
        assertEquals(emptyList<List<Int?>>(), v4StickerGridRows(emptyList<Int>()))
        val rows = v4StickerGridRows((1..6).toList())
        assertEquals(listOf(listOf(1, 2, 3, 4), listOf(5, 6, null, null)), rows)
        assertTrue(v4StickerGridRows((1..4).toList()).all { it.size == V4_STICKER_GRID_COLUMNS })
        assertFalse(v4StickerGridRows((1..4).toList()).flatten().contains(null))
    }
}
