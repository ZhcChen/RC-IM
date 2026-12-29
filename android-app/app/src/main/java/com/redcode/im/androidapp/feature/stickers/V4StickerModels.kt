package com.redcode.im.androidapp.feature.stickers

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.StickerPack

// v4 我的贴纸 / 贴纸商店 / 贴纸包详情（011 T031）的纯显示逻辑：加载、增删与错误文案仍由三个 ViewModel 负责。

/** 列表页阶段：首次加载且无内容 → 加载；无内容 → 空态；否则列表（与 v3 判定顺序一致）。 */
enum class V4StickerListPhase { Loading, Empty, Content }

fun v4StickerListPhase(isLoading: Boolean, isEmpty: Boolean): V4StickerListPhase =
    when {
        isLoading && isEmpty -> V4StickerListPhase.Loading
        isEmpty -> V4StickerListPhase.Empty
        else -> V4StickerListPhase.Content
    }

/** 商店阶段：有错误且无内容时只显示错误条，不再叠加空态（v3 同样不显示空态）。 */
fun v4StickerStorePhase(isLoading: Boolean, isEmpty: Boolean, errorMessage: String?): V4StickerListPhase? =
    when (val phase = v4StickerListPhase(isLoading, isEmpty)) {
        V4StickerListPhase.Empty -> phase.takeIf { errorMessage == null }
        else -> phase
    }

/** 商店空态：未搜索 = 目录为空；搜索无结果 = 换个关键词。 */
data class V4StickerEmpty(@param:DrawableRes val icon: Int, @param:StringRes val title: Int, @param:StringRes val text: Int)

fun v4StickerStoreEmpty(query: String): V4StickerEmpty =
    if (query.isBlank()) {
        V4StickerEmpty(R.drawable.v4_ic_sticker, R.string.sticker_catalogue_empty, R.string.sticker_catalogue_empty_hint)
    } else {
        V4StickerEmpty(R.drawable.v4_ic_search, R.string.no_matching_sticker_packs, R.string.try_another_keyword)
    }

/** 行尾按钮（原型胶囊）：添加 = 主色实底，移除 = 危险色浅底；处理中显示加载圈。 */
data class V4StickerRowAction(val add: Boolean, val busy: Boolean, val tag: String)

/** 我的贴纸：只能移除。 */
fun v4MyStickerAction(pack: StickerPack, removingIds: Set<String>): V4StickerRowAction =
    V4StickerRowAction(add = false, busy = pack.id in removingIds, tag = "my-sticker-remove-${pack.id}")

/** 商店：已添加可移除，未添加可添加；标签与 v3 一致。 */
fun v4StoreStickerAction(pack: StickerPack, mutatingIds: Set<String>): V4StickerRowAction =
    V4StickerRowAction(
        add = !pack.isAdded,
        busy = pack.id in mutatingIds,
        tag = "sticker-pack-${if (pack.isAdded) "remove" else "add"}-${pack.id}",
    )

@StringRes
fun v4StickerActionLabel(action: V4StickerRowAction): Int = if (action.add) R.string.add else R.string.remove

/** 副标题：我的贴纸显示“已添加 n 个”，商店优先说明、其次“n 个”；都没有时为 null。 */
sealed interface V4StickerSubtitle {
    data class Count(@param:StringRes val res: Int, val count: Int) : V4StickerSubtitle

    data class Raw(val text: String) : V4StickerSubtitle
}

fun v4MyStickerSubtitle(pack: StickerPack): V4StickerSubtitle? =
    if (pack.items.isNotEmpty()) {
        V4StickerSubtitle.Count(R.string.sticker_added_count, pack.items.size)
    } else {
        pack.description?.takeIf { it.isNotBlank() }?.let(V4StickerSubtitle::Raw)
    }

fun v4StoreStickerSubtitle(pack: StickerPack): V4StickerSubtitle? =
    pack.description?.takeIf { it.isNotBlank() }?.let(V4StickerSubtitle::Raw)
        ?: if (pack.items.isNotEmpty()) V4StickerSubtitle.Count(R.string.sticker_count, pack.items.size) else null

/** 详情阶段：加载中且没有数据 → 加载；没有数据 → 找不到（可重试）；否则内容。 */
enum class V4StickerDetailPhase { Loading, Missing, Content }

fun v4StickerDetailPhase(isLoading: Boolean, hasPack: Boolean): V4StickerDetailPhase =
    when {
        hasPack -> V4StickerDetailPhase.Content
        isLoading -> V4StickerDetailPhase.Loading
        else -> V4StickerDetailPhase.Missing
    }

/** 详情底部按钮文案：已添加 → 移除（处理中），未添加 → 添加（下载中）。 */
@StringRes
fun v4StickerDetailActionLabel(isAdded: Boolean, isMutating: Boolean): Int =
    when {
        isAdded && isMutating -> R.string.processing
        isAdded -> R.string.remove_sticker_pack
        isMutating -> R.string.downloading
        else -> R.string.add_sticker_pack
    }

/** 贴纸网格固定 4 列，最后一行用空位补齐。 */
const val V4_STICKER_GRID_COLUMNS = 4

fun <T> v4StickerGridRows(items: List<T>, columns: Int = V4_STICKER_GRID_COLUMNS): List<List<T?>> =
    items.chunked(columns).map { row -> row + List(columns - row.size) { null } }
