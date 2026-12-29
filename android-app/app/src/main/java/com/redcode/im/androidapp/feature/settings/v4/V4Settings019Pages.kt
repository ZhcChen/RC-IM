package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.media.StorageCategory
import com.redcode.im.androidapp.data.preferences.AutoDownloadMediaType
import com.redcode.im.androidapp.data.preferences.AutoDownloadNetwork
import com.redcode.im.androidapp.data.preferences.AutoDownloadPreferenceStore
import com.redcode.im.androidapp.data.preferences.AutoDownloadPreferences
import com.redcode.im.androidapp.data.preferences.AutoDownloadTargets
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionRule
import com.redcode.im.androidapp.data.usersettings.UserSettingsPatch
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastState
import com.redcode.im.androidapp.ui.v4.v4AvatarColorIndex
import kotlinx.coroutines.launch

// 019 设置页：自动翻译、隐私例外名单与选人、数据与存储的分类占用与自动下载矩阵。

// region 自动翻译（FR-030）

@Composable
internal fun V4AutoTranslatePage(
    state: V4UserSettingsState,
    entitlements: Entitlements,
    onPatch: (UserSettingsPatch) -> Unit,
    onBack: () -> Unit,
) {
    var targetSheet by remember { mutableStateOf(false) }
    val settings = state.settings
    val languages = V4AutoTranslateOptions.languages(entitlements)
    V4StScaffold(title = appString(R.string.v4_019s_translate_title), onBack = onBack, modifier = Modifier.testTag("settings-translate-screen")) {
        Text(
            appString(R.string.v4_019s_translate_intro),
            style = V4Theme.typography.sm,
            color = V4Theme.colors.textSecondary,
            modifier = Modifier.padding(horizontal = 32.dp, vertical = 8.dp),
        )
        if (settings == null) {
            Row(Modifier.fillMaxWidth().padding(24.dp), horizontalArrangement = Arrangement.Center) { V4Spinner() }
            return@V4StScaffold
        }
        V4Section {
            V4ListRow(
                label = appString(R.string.v4_019s_translate_receive_auto),
                trailing = V4RowTrailing.Switch(settings.translateReceiveAuto) { onPatch(UserSettingsPatch(translateReceiveAuto = it)) },
                modifier = Modifier.testTag("toggle-translate-receive"),
            )
            if (V4AutoTranslateOptions.showsKeepOriginal(entitlements)) {
                V4ListRow(
                    label = appString(R.string.v4_019s_translate_keep_original),
                    subtitle = appString(R.string.v4_019s_translate_keep_original_hint),
                    trailing = V4RowTrailing.Switch(settings.translateKeepOriginal) { onPatch(UserSettingsPatch(translateKeepOriginal = it)) },
                    divider = true,
                    modifier = Modifier.testTag("toggle-translate-keep-original"),
                )
            }
            V4ListRow(
                label = appString(R.string.v4_019s_translate_target),
                trailing = V4RowTrailing.Value(appString(V4AutoTranslateOptions.labelRes(settings.translateTargetLang.orEmpty())), chevron = true),
                divider = true,
                modifier = Modifier.testTag("translate-target"),
                onClick = { targetSheet = true },
            )
        }
        V4Section(title = appString(R.string.v4_019s_translate_skip), footer = appString(R.string.v4_019s_translate_skip_footer)) {
            languages.forEachIndexed { index, lang ->
                V4ListRow(
                    label = appString(V4AutoTranslateOptions.labelRes(lang)),
                    trailing = V4RowTrailing.Check(lang in settings.translateSkipLangs),
                    divider = index > 0,
                    modifier = Modifier.testTag("translate-skip-$lang"),
                    onClick = { onPatch(UserSettingsPatch(translateSkipLangs = V4AutoTranslateOptions.toggleSkip(settings.translateSkipLangs, lang))) },
                )
            }
        }
        Text(
            appString(R.string.v4_019s_translate_note),
            style = V4Theme.typography.xs,
            color = V4Theme.colors.textSecondary,
            modifier = Modifier.padding(horizontal = 32.dp, vertical = 8.dp),
        )
    }
    if (targetSheet && settings != null) {
        val options = listOf<String?>(null) + languages
        V4StChoiceSheet(
            title = appString(R.string.v4_019s_translate_target),
            options = options.map { appString(V4AutoTranslateOptions.labelRes(it.orEmpty())) },
            selectedIndex = options.indexOf(settings.translateTargetLang).coerceAtLeast(0),
            onSelect = { index ->
                val lang = options[index]
                onPatch(if (lang == null) UserSettingsPatch(clearsTranslateTargetLang = true) else UserSettingsPatch(translateTargetLang = lang))
            },
            onDismissed = { targetSheet = false },
            testTagPrefix = "translate-target-option",
        )
    }
}

// endregion

// region 隐私例外（FR-034）

/** 隐私页的“例外”分组：手机号可见、按手机号找到我、拉我进群三条规则的入口。 */
@Composable
internal fun V4PrivacyExceptionsSection(controller: V4PrivacyExceptionsController, onOpen: (PrivacyExceptionRule) -> Unit) {
    val state by controller.state.collectAsState()
    V4Section(title = appString(R.string.v4_019s_exceptions_section), footer = appString(R.string.v4_019s_exceptions_section_footer)) {
        PrivacyExceptionRule.entries.forEachIndexed { index, rule ->
            V4ListRow(
                label = appString(rule.titleRes()),
                trailing = V4RowTrailing.Value(if (state.loaded) state.list(rule).summaryText() else "", chevron = true),
                divider = index > 0,
                modifier = Modifier.testTag("privacy-exceptions-${rule.wire}"),
                onClick = { onOpen(rule) },
            )
        }
    }
}

@Composable
internal fun V4PrivacyExceptionsPage(
    rule: PrivacyExceptionRule,
    controller: V4PrivacyExceptionsController,
    contacts: List<Contact>,
    fetchUser: suspend (String) -> Contact?,
    toast: V4ToastState,
    onPick: (allow: Boolean) -> Unit,
    onBack: () -> Unit,
) {
    val state by controller.state.collectAsState()
    val scope = rememberCoroutineScope()
    val list = state.list(rule)
    val known = remember { mutableStateMapOf<String, Contact>() }
    LaunchedEffect(rule) { controller.load(rule) }
    LaunchedEffect(state.notice) {
        state.notice?.let {
            toast.show(it)
            controller.clearNotice()
        }
    }
    // 名单里不在联系人里的人：按 id 读资料补名字。
    LaunchedEffect(list, contacts) {
        val ids = (list.alwaysAllow + list.neverAllow).filter { id -> contacts.none { it.userId == id } && id !in known }
        ids.forEach { id -> runCatchingCancellable { fetchUser(id) }.getOrNull()?.let { known[id] = it } }
    }
    fun nameOf(id: String): String = (contacts.firstOrNull { it.userId == id } ?: known[id])?.let { it.remark?.takeIf(String::isNotBlank) ?: it.displayName } ?: id.take(8)

    V4StScaffold(title = appString(rule.titleRes()), onBack = onBack, modifier = Modifier.testTag("privacy-exceptions-screen")) {
        Text(
            appString(rule.footerRes()),
            style = V4Theme.typography.sm,
            color = V4Theme.colors.textSecondary,
            modifier = Modifier.padding(horizontal = 32.dp, vertical = 8.dp),
        )
        listOf(true, false).forEach { allow ->
            val ids = if (allow) list.alwaysAllow else list.neverAllow
            V4Section(title = appString(if (allow) R.string.v4_019s_exceptions_always else R.string.v4_019s_exceptions_never)) {
                V4ListRow(
                    label = appString(R.string.v4_019s_exceptions_add),
                    tone = V4RowTone.Accent,
                    enabled = !state.isSaving,
                    modifier = Modifier.testTag("privacy-exceptions-add-${if (allow) "allow" else "never"}"),
                    onClick = { onPick(allow) },
                )
                ids.forEach { id ->
                    V4ListRow(
                        label = nameOf(id),
                        leading = { V4Avatar(name = nameOf(id), size = 32.dp, colorIndex = v4AvatarColorIndex(id)) },
                        trailing = V4RowTrailing.Value(appString(R.string.v4_019s_exceptions_remove)),
                        divider = true,
                        enabled = !state.isSaving,
                        modifier = Modifier.testTag("privacy-exceptions-item-$id"),
                        onClick = { scope.launch { controller.save(list.removing(id)) } },
                    )
                }
            }
        }
        if (state.isLoading && !state.loaded) {
            Row(Modifier.fillMaxWidth().padding(16.dp), horizontalArrangement = Arrangement.Center) { V4Spinner() }
        }
    }
}

/** 从联系人里多选加入名单（已在另一份名单里的人会被移过来）。 */
@Composable
internal fun V4PrivacyExceptionPickPage(
    rule: PrivacyExceptionRule,
    allow: Boolean,
    controller: V4PrivacyExceptionsController,
    contacts: List<Contact>,
    onBack: () -> Unit,
) {
    val state by controller.state.collectAsState()
    val scope = rememberCoroutineScope()
    val list = state.list(rule)
    val existing = if (allow) list.alwaysAllow else list.neverAllow
    var query by rememberSaveable { mutableStateOf("") }
    val selected = remember { mutableStateMapOf<String, Boolean>() }
    val candidates =
        contacts
            .filter { it.userId !in existing }
            .filter { c ->
                val q = query.trim()
                q.isEmpty() || listOfNotNull(c.displayName, c.remark, c.nickname, c.accountName).any { it.contains(q, ignoreCase = true) }
            }
    V4StScaffold(
        title = appString(if (allow) R.string.v4_019s_exceptions_always else R.string.v4_019s_exceptions_never),
        onBack = onBack,
        modifier = Modifier.testTag("privacy-exceptions-pick-screen"),
        actions = {
            V4RoundButton(
                onClick = {
                    val ids = selected.filterValues { it }.keys
                    if (ids.isEmpty()) {
                        onBack()
                    } else {
                        scope.launch { if (controller.save(list.adding(ids, allow))) onBack() }
                    }
                },
                text = appString(R.string.v4_folders_sort_done),
                modifier = Modifier.testTag("privacy-exceptions-pick-done"),
            )
        },
    ) {
        V4SearchField(
            value = query,
            onValueChange = { query = it },
            background = V4Theme.colors.sectionBackground,
            placeholder = appString(R.string.v4_groups_search_people),
            modifier = Modifier.padding(horizontal = 16.dp).testTag("privacy-exceptions-pick-search"),
        )
        Spacer(Modifier.height(8.dp))
        if (candidates.isEmpty()) {
            V4EmptyState(title = appString(R.string.no_contacts), icon = R.drawable.v4_ic_users, modifier = Modifier.padding(top = 40.dp))
        } else {
            V4Section(title = appString(R.string.v4_019s_exceptions_pick_count, selected.count { it.value })) {
                candidates.forEachIndexed { index, contact ->
                    val name = contact.remark?.takeIf(String::isNotBlank) ?: contact.displayName
                    val inOther = contact.userId in (if (allow) list.neverAllow else list.alwaysAllow)
                    V4ListRow(
                        label = name,
                        subtitle = if (inOther) appString(if (allow) R.string.v4_019s_exceptions_in_never else R.string.v4_019s_exceptions_in_always) else null,
                        leading = { V4Avatar(name = name, size = 36.dp, colorIndex = v4AvatarColorIndex(contact.userId)) },
                        trailing = V4RowTrailing.Check(selected[contact.userId] == true),
                        divider = index > 0,
                        modifier = Modifier.testTag("privacy-exceptions-pick-${contact.userId}"),
                        onClick = { selected[contact.userId] = selected[contact.userId] != true },
                    )
                }
            }
        }
    }
}

// endregion

// region 数据与存储（FR-031）

/** 存储占用分类：每类一行（大小），点击确认后清理该类缓存。 */
@Composable
internal fun V4StorageCategoriesSection(
    breakdown: suspend () -> Map<StorageCategory, Long>,
    clear: suspend (StorageCategory) -> Unit,
    refreshKey: Any?,
    toast: V4ToastState?,
) {
    val scope = rememberCoroutineScope()
    var sizes by remember { mutableStateOf<Map<StorageCategory, Long>?>(null) }
    var confirm by remember { mutableStateOf<StorageCategory?>(null) }
    var clearing by remember { mutableStateOf<StorageCategory?>(null) }
    LaunchedEffect(refreshKey) { sizes = runCatchingCancellable { breakdown() }.getOrNull() }
    V4Section(title = appString(R.string.v4_019s_storage_section), footer = appString(R.string.v4_019s_storage_footer)) {
        StorageCategory.entries.forEachIndexed { index, category ->
            val size = sizes?.get(category)
            V4ListRow(
                label = appString(category.labelRes()),
                trailing =
                    if (clearing == category) {
                        V4RowTrailing.Value(appString(R.string.clearing))
                    } else {
                        V4RowTrailing.Value(size?.let(::v4FormatBytes) ?: "…", chevron = (size ?: 0L) > 0L)
                    },
                divider = index > 0,
                enabled = clearing == null && (size ?: 0L) > 0L,
                modifier = Modifier.testTag("data-storage-${category.name.lowercase()}"),
                onClick = { confirm = category },
            )
        }
    }
    confirm?.let { category ->
        val label = appString(category.labelRes())
        val done = appString(R.string.v4_019s_storage_cleared, label)
        V4StConfirm(
            title = appString(R.string.v4_019s_storage_clear_title, label),
            text = appString(R.string.v4_019s_storage_clear_text),
            confirmLabel = appString(R.string.clear_cache),
            onConfirm = {
                scope.launch {
                    clearing = category
                    runCatchingCancellable { clear(category) }
                    sizes = runCatchingCancellable { breakdown() }.getOrNull()
                    clearing = null
                    toast?.show(done)
                }
            },
            onDismissed = { confirm = null },
            confirmTestTag = "data-storage-clear-confirm",
        )
    }
}

/** 自动下载矩阵：每种网络一组，三种媒体各选会话范围，另有大小上限。设备级，立即保存。 */
@Composable
internal fun V4AutoDownloadSections(store: AutoDownloadPreferenceStore) {
    val prefs by store.state.collectAsState()
    var targetSheet by remember { mutableStateOf<Pair<AutoDownloadNetwork, AutoDownloadMediaType>?>(null) }
    var limitSheet by remember { mutableStateOf<AutoDownloadNetwork?>(null) }
    AutoDownloadNetwork.entries.forEach { network ->
        val rule = prefs.rule(network)
        val netKey = network.name.lowercase()
        V4Section(title = appString(network.sectionRes()), footer = if (network == AutoDownloadNetwork.Wifi) appString(R.string.v4_019s_autodl_footer) else null) {
            AutoDownloadMediaType.entries.forEachIndexed { index, media ->
                V4ListRow(
                    label = appString(media.labelRes()),
                    trailing = V4RowTrailing.Value(appString(rule.targets(media).labelRes()), chevron = true),
                    divider = index > 0,
                    modifier = Modifier.testTag("autodl-$netKey-${media.name.lowercase()}"),
                    onClick = { targetSheet = network to media },
                )
            }
            V4ListRow(
                label = appString(R.string.v4_019s_autodl_limit),
                trailing = V4RowTrailing.Value(v4AutoDownloadLimitText(rule.maxBytes), chevron = true),
                divider = true,
                modifier = Modifier.testTag("autodl-$netKey-limit"),
                onClick = { limitSheet = network },
            )
        }
    }
    targetSheet?.let { (network, media) ->
        val current = prefs.rule(network).targets(media)
        V4StChoiceSheet(
            title = "${appString(network.sectionRes())} · ${appString(media.labelRes())}",
            options = AutoDownloadTargets.options.map { appString(it.labelRes()) },
            selectedIndex = AutoDownloadTargets.options.indexOf(current),
            onSelect = { index -> store.update { it.with(network, it.rule(network).with(media, AutoDownloadTargets.options[index])) } },
            onDismissed = { targetSheet = null },
            testTagPrefix = "autodl-option",
        )
    }
    limitSheet?.let { network ->
        val options = AutoDownloadPreferences.sizeLimitOptions
        V4StChoiceSheet(
            title = appString(R.string.v4_019s_autodl_limit),
            options = options.map(::v4AutoDownloadLimitText),
            selectedIndex = options.indexOf(prefs.rule(network).maxBytes),
            onSelect = { index -> store.update { it.with(network, it.rule(network).copy(maxBytes = options[index])) } },
            onDismissed = { limitSheet = null },
            testTagPrefix = "autodl-limit-option",
        )
    }
}

// endregion
