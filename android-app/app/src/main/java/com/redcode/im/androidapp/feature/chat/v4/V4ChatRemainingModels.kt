package com.redcode.im.androidapp.feature.chat.v4

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.feature.chat.VoiceTranscriptionPhase
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter

// 聊天模块 v4 收尾（011 T031）的纯逻辑：全局搜索的状态与片段、聊天信息页的可见项、投票创建校验、
// 翻译语言选择、文件类型、发送进度、语音转写面板等。视图只读这些结果，便于 JVM 单测。

// region 全局搜索

// 全局搜索的分段与主体状态见 V4GlobalSearchModels.kt（011 T047）。

/** 关键词 / 建议胶囊最多显示的个数（v3 同样只显示前 4 个）。 */
const val V4_GLOBAL_SEARCH_CHIP_LIMIT = 4

fun v4GlobalSearchChips(values: List<String>): List<String> =
    values.map { it.trim() }.filter { it.isNotEmpty() }.distinct().take(V4_GLOBAL_SEARCH_CHIP_LIMIT)

/**
 * 消息片段（原型 `snippet`）：命中位置在第 18 个字符之后时从命中前 12 个字符截起并加“…”，保证关键词可见；
 * 关键词为空或未命中时原样返回。比较时忽略大小写。
 */
fun v4SearchSnippet(text: String, query: String): String {
    val keyword = query.trim()
    if (keyword.isEmpty()) return text
    val index = text.indexOf(keyword, ignoreCase = true)
    if (index <= 18) return text
    return "…" + text.substring(index - 12)
}

/** 一条全局搜索结果所在会话的分组：同一会话的结果按出现顺序放在一起（服务端已按相关度 / 时间排好）。 */
data class V4GlobalSearchGroup(val roomId: String, val results: List<GlobalMessageSearchResult>)

fun v4GlobalSearchGroups(results: List<GlobalMessageSearchResult>): List<V4GlobalSearchGroup> =
    results
        .groupBy { it.roomId }
        .map { (roomId, items) -> V4GlobalSearchGroup(roomId, items) }

/** 结果行右侧的时间：今天 HH:mm，今年 MM-dd，更早 yyyy-MM-dd。 */
fun v4GlobalSearchTime(at: Instant, now: Instant = Instant.now(), zone: ZoneId = ZoneId.systemDefault()): String {
    val day = at.atZone(zone).toLocalDate()
    val today = LocalDate.ofInstant(now, zone)
    val pattern =
        when {
            day == today -> "HH:mm"
            day.year == today.year -> "MM-dd"
            else -> "yyyy-MM-dd"
        }
    return at.atZone(zone).format(DateTimeFormatter.ofPattern(pattern))
}

// endregion

// region 聊天信息

/** 聊天信息页的行。 */
enum class V4ChatInfoItem { Announcement, Muted, Pinned, Search, Settings, ClearHistory }

/**
 * 聊天信息页按分组排列的可见行：群聊先有“群公告”；免打扰 / 置顶一组；搜索聊天记录 / 聊天设置一组；清空聊天记录单独一组。
 * 收藏夹没有免打扰与置顶以外的差异，清空入口照常显示但不可用（见 [v4ChatInfoClearEnabled]）。
 */
fun v4ChatInfoSections(roomType: ChatRoomType): List<List<V4ChatInfoItem>> =
    listOfNotNull(
        listOf(V4ChatInfoItem.Announcement).takeIf { roomType == ChatRoomType.Group },
        listOf(V4ChatInfoItem.Muted, V4ChatInfoItem.Pinned),
        listOf(V4ChatInfoItem.Search, V4ChatInfoItem.Settings),
        listOf(V4ChatInfoItem.ClearHistory),
    )

fun v4ChatInfoClearEnabled(canClearHistory: Boolean, roomType: ChatRoomType): Boolean =
    canClearHistory && roomType != ChatRoomType.Favorite

/** 私聊资料头的副标题：“@账号 · 签名”，都没有时为 null（显示“用户”）。 */
fun v4ChatInfoDirectSubtitle(accountName: String?, signature: String?): String? =
    listOfNotNull(
        accountName?.trim()?.takeIf { it.isNotEmpty() }?.let { "@$it" },
        signature?.trim()?.takeIf { it.isNotEmpty() },
    ).joinToString(" · ").ifEmpty { null }

/** 私聊资料加载状态行：加载中 / 失败（可重试）/ 不显示。 */
enum class V4ChatInfoContactState { Loading, Failed, Hidden }

fun v4ChatInfoContactState(loading: Boolean, failed: Boolean): V4ChatInfoContactState =
    when {
        loading -> V4ChatInfoContactState.Loading
        failed -> V4ChatInfoContactState.Failed
        else -> V4ChatInfoContactState.Hidden
    }

// endregion

// region 投票

/** 创建投票的选项个数上下限（v3 规则）。 */
const val V4_POLL_MIN_OPTIONS = 2
const val V4_POLL_MAX_OPTIONS = 12

fun v4PollCanAddOption(count: Int, saving: Boolean): Boolean = count < V4_POLL_MAX_OPTIONS && !saving

fun v4PollCanRemoveOption(count: Int): Boolean = count > V4_POLL_MIN_OPTIONS

/**
 * 创建页底部错误条文案：校验失败优先；结果不确定；有服务端文案时用它；否则通用失败。都不是时为 null。
 */
sealed interface V4PollCreateError {
    data class Res(@param:StringRes val res: Int) : V4PollCreateError

    data class Text(val text: String) : V4PollCreateError
}

fun v4PollCreateError(invalid: Boolean, failed: Boolean, uncertain: Boolean, failureMessage: String?): V4PollCreateError? =
    when {
        invalid -> V4PollCreateError.Res(R.string.poll_invalid)
        !failed -> null
        uncertain -> V4PollCreateError.Res(R.string.poll_uncertain)
        !failureMessage.isNullOrBlank() -> V4PollCreateError.Text(failureMessage)
        else -> V4PollCreateError.Res(R.string.poll_failed)
    }

/** 附件面板“投票”页的入口状态：可创建 / 暂不可用（显示原因与“重新加载”）。 */
data class V4AttachPollState(val createEnabled: Boolean, val showRetry: Boolean)

fun v4AttachPollState(available: Boolean, editing: Boolean, uploading: Boolean): V4AttachPollState =
    V4AttachPollState(createEnabled = available && !editing && !uploading, showRetry = !available)

// endregion

// region 翻译

/** 原文 / 目标语言的选项（界面可选语言，顺序固定），附带是否选中。 */
fun v4TranslationLanguageOptions(selected: TranslationLanguage): List<Pair<TranslationLanguage, Boolean>> =
    TranslationLanguage.selectable.map { it to (it == selected) }

/** 目标语言的选项：在 [v4TranslationLanguageOptions] 基础上，有 `i18n.translation_zh` 权益时含简体中文。 */
fun v4TranslationTargetOptions(
    selected: TranslationLanguage,
    entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements,
): List<Pair<TranslationLanguage, Boolean>> =
    TranslationLanguage.targetOptions(entitlements).map { it to (it == selected) }

fun v4TranslationPairValid(source: TranslationLanguage, target: TranslationLanguage): Boolean = source != target

@StringRes
fun v4TranslationLanguageLabel(language: TranslationLanguage): Int =
    when (language) {
        TranslationLanguage.Zh -> R.string.translation_language_zh
        TranslationLanguage.En -> R.string.translation_language_en
        TranslationLanguage.Es -> R.string.translation_language_es
    }

// endregion

// region 消息附件与发送状态

/** 文件气泡的类型名（压缩包 / Word / PPT / Excel / 其他），按扩展名或 MIME 判断。 */
@StringRes
fun v4FileKindLabel(name: String, mime: String?): Int {
    val lower = name.lowercase()
    val mimeValue = mime?.lowercase().orEmpty()
    fun ext(vararg values: String) = values.any { lower.endsWith(it) }
    fun mimeHas(vararg values: String) = values.any { it in mimeValue }
    return when {
        ext(".zip", ".rar", ".7z", ".tar", ".gz") || mimeHas("zip", "rar", "7z", "tar", "gzip") -> R.string.g1_file_kind_archive
        ext(".doc", ".docx") || mimeHas("word", "msword") -> R.string.g1_file_kind_word
        ext(".ppt", ".pptx") || mimeHas("presentation", "powerpoint") -> R.string.g1_file_kind_ppt
        ext(".xls", ".xlsx", ".csv") || mimeHas("sheet", "excel") -> R.string.g1_file_kind_excel
        else -> R.string.g1_file_kind_unknown
    }
}

/** 发送中进度圈里的百分比（0..100）。 */
fun v4SendProgressPercent(progress: Float): Int = Math.round(progress.coerceIn(0f, 1f) * 100f).coerceIn(0, 100)

/** 会话内“聊天设置”条：字号百分比文字（缩放 1.0 → 100）。 */
fun v4FontScalePercent(scale: Float): Int = Math.round(scale * 100f)

// endregion

// region 语音转写

/** 转写面板（原型无对应设计，按 v4 卡片绘制）显示的内容。 */
enum class V4TranscriptionPanel { Hidden, Preparing, Transcribing, Result, Error }

fun v4TranscriptionPanel(phase: VoiceTranscriptionPhase): V4TranscriptionPanel =
    when (phase) {
        VoiceTranscriptionPhase.Idle -> V4TranscriptionPanel.Hidden
        VoiceTranscriptionPhase.PreparingModel -> V4TranscriptionPanel.Preparing
        VoiceTranscriptionPhase.Transcribing -> V4TranscriptionPanel.Transcribing
        VoiceTranscriptionPhase.Success -> V4TranscriptionPanel.Result
        VoiceTranscriptionPhase.Error -> V4TranscriptionPanel.Error
    }

/** 模型下载进度百分比（未知时为 0）。 */
fun v4TranscriptionPercent(progress: Float?): Int = ((progress ?: 0f).coerceIn(0f, 1f) * 100f).toInt()

// endregion
