package com.redcode.im.androidapp.feature.chat

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter

// v4 收藏页（原型 `chat/saved`，011 T031）的纯显示逻辑：收藏的加载、移除与打开仍由 FavoritesViewModel / 外壳负责。

/** 页面阶段：沿用 v3 顺序——首次加载 → 加载圈，有错误 → 错误，无收藏 → 空态，否则列表。 */
enum class V4FavoritesPhase { Loading, Error, Empty, Content }

/** 收藏页状态 → 全局 [com.redcode.im.androidapp.ui.v4.V4ContentPhase]（011 T031 统一空 / 错 / 加载态）。 */
fun V4FavoritesPhase.toContentPhase(errorMessage: String): com.redcode.im.androidapp.ui.v4.V4ContentPhase =
    when (this) {
        V4FavoritesPhase.Loading -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Loading
        V4FavoritesPhase.Error -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Error(errorMessage)
        V4FavoritesPhase.Empty -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Empty
        V4FavoritesPhase.Content -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Content
    }

fun v4FavoritesPhase(state: FavoritesUiState): V4FavoritesPhase =
    when {
        state.isLoading && state.favorites.isEmpty() -> V4FavoritesPhase.Loading
        state.errorMessage != null -> V4FavoritesPhase.Error
        state.favorites.isEmpty() -> V4FavoritesPhase.Empty
        else -> V4FavoritesPhase.Content
    }

/** 消息类型 → v4 图标（v3 的 Material 图标一一替换）。 */
@DrawableRes
fun v4FavoriteTypeIcon(messageType: String): Int =
    when (messageType) {
        "file" -> R.drawable.v4_ic_file
        "link" -> R.drawable.v4_ic_link
        "image" -> R.drawable.v4_ic_image
        "audio" -> R.drawable.v4_ic_mic
        "video" -> R.drawable.v4_ic_video
        "contact_card", "contact" -> R.drawable.v4_ic_user
        else -> R.drawable.v4_ic_bookmark
    }

/** 消息类型文案（与 v3 一致）。 */
@StringRes
fun v4FavoriteTypeLabel(messageType: String): Int =
    when (messageType) {
        "text" -> R.string.g1_type_text
        "file" -> R.string.file
        "link" -> R.string.g1_type_link
        "image" -> R.string.image
        "audio" -> R.string.voice
        "video" -> R.string.g1_type_video
        "contact_card", "contact" -> R.string.g1_type_contact_card
        else -> R.string.g1_type_message
    }

/** 收藏时间：今天 / 昨天带时分，其余为 `MM-dd HH:mm`。 */
sealed interface V4FavoriteTime {
    data class Today(val time: String) : V4FavoriteTime

    data class Yesterday(val time: String) : V4FavoriteTime

    data class Date(val text: String) : V4FavoriteTime
}

private val favoriteTimeFormatter: DateTimeFormatter = DateTimeFormatter.ofPattern("HH:mm")
private val favoriteDateFormatter: DateTimeFormatter = DateTimeFormatter.ofPattern("MM-dd HH:mm")

fun v4FavoriteTime(instant: Instant, now: Instant = Instant.now(), zone: ZoneId = ZoneId.systemDefault()): V4FavoriteTime {
    val zoned = instant.atZone(zone)
    val today: LocalDate = now.atZone(zone).toLocalDate()
    return when (zoned.toLocalDate()) {
        today -> V4FavoriteTime.Today(zoned.format(favoriteTimeFormatter))
        today.minusDays(1) -> V4FavoriteTime.Yesterday(zoned.format(favoriteTimeFormatter))
        else -> V4FavoriteTime.Date(zoned.format(favoriteDateFormatter))
    }
}

/** 收藏行：标题为所在会话名（找不到会话时为 null，界面显示“收藏的消息”），预览为空表示原消息已删除。 */
data class V4FavoriteRow(
    val favorite: FavoriteMessage,
    val title: String?,
    @param:DrawableRes val icon: Int,
    @param:StringRes val typeLabel: Int,
    val time: V4FavoriteTime,
    val preview: String?,
    val removing: Boolean,
)

fun v4FavoriteRows(
    state: FavoritesUiState,
    chats: List<ChatSummary>,
    now: Instant = Instant.now(),
    zone: ZoneId = ZoneId.systemDefault(),
): List<V4FavoriteRow> =
    state.favorites.map { favorite ->
        V4FavoriteRow(
            favorite = favorite,
            title = chats.firstOrNull { it.roomId == favorite.roomId }?.title?.takeIf { it.isNotBlank() },
            icon = v4FavoriteTypeIcon(favorite.messageType),
            typeLabel = v4FavoriteTypeLabel(favorite.messageType),
            time = v4FavoriteTime(favorite.favoritedAt, now, zone),
            preview = favorite.content.takeIf { it.isNotBlank() },
            removing = favorite.messageId in state.removingIds,
        )
    }

/** 移除按钮文案：移除中显示“处理中”。 */
@StringRes
fun v4FavoriteRemoveLabel(removing: Boolean): Int = if (removing) R.string.processing else R.string.unfavorite
