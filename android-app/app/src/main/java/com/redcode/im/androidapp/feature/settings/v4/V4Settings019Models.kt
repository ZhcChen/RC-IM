package com.redcode.im.androidapp.feature.settings.v4

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.media.StorageCategory
import com.redcode.im.androidapp.data.preferences.AutoDownloadMediaType
import com.redcode.im.androidapp.data.preferences.AutoDownloadNetwork
import com.redcode.im.androidapp.data.preferences.AutoDownloadTargets
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionList
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionRule
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionRules
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionsRepository
import com.redcode.im.androidapp.data.usersettings.TranslateLanguages
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.update

// 019（消息能力补齐）设置相关的纯逻辑：自动翻译选项、隐私例外名单控制器、存储分类与自动下载矩阵的文案映射。

// region 外壳注入

/**
 * 019 设置页额外依赖（由外壳从 AppContainer 提供；为 null 时相关入口隐藏或降级为本机项）。
 */
class V4SettingsServices(
    val privacyExceptions: V4PrivacyExceptionsController? = null,
    val contacts: Flow<List<Contact>> = flowOf(emptyList()),
    /** 例外名单里非好友的人：按 id 读资料以显示名字。 */
    val fetchUser: suspend (String) -> Contact? = { null },
    /** 附件缓存按类别统计（“其他”含头像 / 表情缓存）；null 表示没有附件缓存。 */
    val storageBreakdown: (suspend () -> Map<StorageCategory, Long>)? = null,
    val clearStorage: suspend (StorageCategory) -> Unit = {},
    /** 023：“我的订阅”兑换控制器；null 时页面仍可打开，兑换按“服务未开放”提示。 */
    val subscription: V4SubscriptionController? = null,
)

// endregion

// region 自动翻译

object V4AutoTranslateOptions {
    /** 可选语言：中文需开通 `i18n.translation_zh`（正常版翻译语言不含中文）。 */
    fun languages(entitlements: Entitlements): List<String> = TranslateLanguages.all.filter { it != "zh" || entitlements.translationZh }

    @StringRes
    fun labelRes(lang: String): Int =
        when (lang) {
            "zh" -> R.string.v4_019s_lang_zh
            "en" -> R.string.v4_019s_lang_en
            "es" -> R.string.v4_019s_lang_es
            else -> R.string.v4_019s_translate_target_follow
        }

    /** “发出翻译时保留原文”只对能发送翻译的账号有意义。 */
    fun showsKeepOriginal(entitlements: Entitlements): Boolean = entitlements.sendTranslation != com.redcode.im.androidapp.data.entitlements.SendTranslationTier.Off

    /** 不翻译的语言多选：切换一项，结果保持白名单顺序。 */
    fun toggleSkip(current: List<String>, lang: String): List<String> {
        val next = if (lang in current) current - lang else current + lang
        return TranslateLanguages.all.filter { it in next }
    }
}

// endregion

// region 隐私例外

data class V4PrivacyExceptionsState(
    val lists: Map<PrivacyExceptionRule, PrivacyExceptionList> = emptyMap(),
    val loaded: Boolean = false,
    val isLoading: Boolean = false,
    val isSaving: Boolean = false,
    val notice: String? = null,
) {
    fun list(rule: PrivacyExceptionRule): PrivacyExceptionList = lists[rule] ?: PrivacyExceptionList(rule)
}

/**
 * 例外名单：[load] 每次进入隐私页 / 例外页重新读取（服务端不推事件）；[save] 乐观替换，失败回滚并给出提示。
 * 不持有协程作用域，调用方负责启动。
 */
class V4PrivacyExceptionsController(
    private val repository: PrivacyExceptionsRepository?,
    private val selfUserId: () -> String?,
) {
    private val mutable = MutableStateFlow(V4PrivacyExceptionsState())
    val state: StateFlow<V4PrivacyExceptionsState> = mutable.asStateFlow()

    val isAvailable: Boolean get() = repository != null

    fun clearNotice() = mutable.update { it.copy(notice = null) }

    suspend fun load(rule: PrivacyExceptionRule? = null) {
        val repository = repository ?: return
        mutable.update { it.copy(isLoading = true) }
        try {
            val fetched = repository.fetch(rule)
            mutable.update { it.copy(lists = it.lists + fetched, loaded = true, isLoading = false) }
        } catch (cancelled: CancellationException) {
            mutable.update { it.copy(isLoading = false) }
            throw cancelled
        } catch (error: Throwable) {
            mutable.update { it.copy(isLoading = false, notice = errorText(error)) }
        }
    }

    /** 整体替换一条规则；本地校验不通过或请求失败返回 false。 */
    suspend fun save(next: PrivacyExceptionList): Boolean {
        val repository = repository ?: return false
        PrivacyExceptionRules.validate(next, selfUserId())?.let { issue ->
            mutable.update { it.copy(notice = issueText(issue)) }
            return false
        }
        val previous = mutable.value.list(next.rule)
        mutable.update { it.copy(lists = it.lists + (next.rule to next), isSaving = true) }
        return try {
            val saved = repository.replace(next)
            mutable.update { it.copy(lists = it.lists + (saved.rule to saved), isSaving = false) }
            true
        } catch (cancelled: CancellationException) {
            mutable.update { it.copy(lists = it.lists + (previous.rule to previous), isSaving = false) }
            throw cancelled
        } catch (error: Throwable) {
            mutable.update { it.copy(lists = it.lists + (previous.rule to previous), isSaving = false, notice = errorText(error)) }
            false
        }
    }

    fun clear() {
        mutable.value = V4PrivacyExceptionsState()
    }

    companion object {
        fun issueText(issue: PrivacyExceptionRules.Issue): String =
            when (issue) {
                PrivacyExceptionRules.Issue.TooMany -> AppText.string(R.string.v4_019s_exceptions_error_too_many, PrivacyExceptionRules.MAX_PER_LIST)
                PrivacyExceptionRules.Issue.Overlap -> AppText.string(R.string.v4_019s_exceptions_error_overlap)
                PrivacyExceptionRules.Issue.ContainsSelf -> AppText.string(R.string.v4_019s_exceptions_error_self)
            }

        fun errorText(error: Throwable): String {
            val failure = error as? NetworkFailure
            return if (failure?.code == 42201) {
                AppText.string(R.string.v4_019s_exceptions_error_invalid)
            } else {
                localizeServerError(error) ?: AppText.string(R.string.v4_settings_save_failed)
            }
        }
    }
}

@StringRes
fun PrivacyExceptionRule.titleRes(): Int =
    when (this) {
        PrivacyExceptionRule.PhoneVisibility -> R.string.v4_019s_exceptions_rule_phone
        PrivacyExceptionRule.PhoneSearch -> R.string.v4_019s_exceptions_rule_search
        PrivacyExceptionRule.GroupInvite -> R.string.v4_019s_exceptions_rule_group
    }

@StringRes
fun PrivacyExceptionRule.footerRes(): Int =
    when (this) {
        PrivacyExceptionRule.PhoneVisibility -> R.string.v4_019s_exceptions_footer_phone
        PrivacyExceptionRule.PhoneSearch -> R.string.v4_019s_exceptions_footer_search
        PrivacyExceptionRule.GroupInvite -> R.string.v4_019s_exceptions_footer_group
    }

/** 例外入口行的值：“+N / −M”，都为空时“无”。 */
fun PrivacyExceptionList.summaryText(): String =
    if (isEmpty) {
        AppText.string(R.string.v4_019s_exceptions_none)
    } else {
        AppText.string(R.string.v4_019s_exceptions_summary, alwaysAllow.size, neverAllow.size)
    }

// endregion

// region 存储与自动下载

@StringRes
fun StorageCategory.labelRes(): Int =
    when (this) {
        StorageCategory.Image -> R.string.v4_019s_storage_images
        StorageCategory.Video -> R.string.v4_019s_storage_videos
        StorageCategory.File -> R.string.v4_019s_storage_files
        StorageCategory.Voice -> R.string.v4_019s_storage_voice
        StorageCategory.AsrModel -> R.string.v4_019s_storage_asr_models
        StorageCategory.Other -> R.string.v4_019s_storage_other
    }

@StringRes
fun AutoDownloadMediaType.labelRes(): Int =
    when (this) {
        AutoDownloadMediaType.Image -> R.string.v4_019s_storage_images
        AutoDownloadMediaType.Video -> R.string.v4_019s_storage_videos
        AutoDownloadMediaType.File -> R.string.v4_019s_storage_files
    }

@StringRes
fun AutoDownloadNetwork.sectionRes(): Int =
    when (this) {
        AutoDownloadNetwork.Cellular -> R.string.v4_019s_autodl_cellular
        AutoDownloadNetwork.Wifi -> R.string.v4_019s_autodl_wifi
    }

@StringRes
fun AutoDownloadTargets.labelRes(): Int =
    when {
        direct && group -> R.string.v4_019s_autodl_all_chats
        direct -> R.string.v4_019s_autodl_direct_only
        group -> R.string.v4_019s_autodl_group_only
        else -> R.string.v4_019s_autodl_off
    }

/** 大小上限文案（null = 不限）。 */
fun v4AutoDownloadLimitText(bytes: Long?): String =
    if (bytes == null) AppText.string(R.string.v4_019s_autodl_no_limit) else AppText.string(R.string.v4_019s_autodl_limit_mb, bytes / (1024L * 1024L))

// endregion
