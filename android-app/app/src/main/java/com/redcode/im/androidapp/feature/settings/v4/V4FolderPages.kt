package com.redcode.im.androidapp.feature.settings.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.zIndex
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.data.chat.ChatFolderDraft
import com.redcode.im.androidapp.feature.chat.v4.V4BuiltInFolder
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastState
import kotlinx.coroutines.launch
import kotlin.math.roundToInt

// 聊天分组（原型 `folders` / `folderForm`）：列表（内置固定 + 自定义 + 排序模式拖动）、新建 / 编辑、选择会话。

@Composable
internal fun V4FoldersPage(
    data: V4FolderData,
    toast: V4ToastState,
    onBack: () -> Unit,
    onEdit: (ChatFolder?) -> Unit,
) {
    val scope = rememberCoroutineScope()
    var sorting by remember { mutableStateOf(false) }
    var dragging by remember { mutableIntStateOf(-1) }
    var dragOffset by remember { mutableFloatStateOf(0f) }
    // 排序模式下的本地顺序；拖动过程中不随远端刷新重置，避免索引失效。
    var order by remember(sorting) { mutableStateOf(data.folders) }
    androidx.compose.runtime.LaunchedEffect(data.folders, sorting) {
        if (dragging < 0) order = data.folders
    }
    val rowHeightPx = with(LocalDensity.current) { 58.dp.toPx() }
    val latestData by androidx.compose.runtime.rememberUpdatedState(data)
    val latestRowHeightPx by androidx.compose.runtime.rememberUpdatedState(rowHeightPx)
    val canCreate = V4ChatFolderRules.canCreate(data.folders.size, data.limit)
    V4StScaffold(
        title = appString(R.string.v4_settings_folders),
        onBack = onBack,
        modifier = Modifier.testTag("settings-folders-screen"),
        actions = {
            if (data.folders.size > 1) {
                V4RoundButton(
                    onClick = { sorting = !sorting },
                    text = appString(if (sorting) R.string.v4_folders_sort_done else R.string.v4_folders_sort),
                    modifier = Modifier.testTag("folders-sort"),
                )
            }
        },
    ) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 24.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Box(Modifier.size(52.dp).background(V4Theme.colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
                V4Icon(R.drawable.v4_ic_folder, contentDescription = null, size = 28.dp, tint = V4Theme.colors.accent)
            }
            Text(appString(R.string.v4_folders_hero), style = V4Theme.typography.sm, color = V4Theme.colors.textSecondary, modifier = Modifier.weight(1f))
        }
        V4Section(title = appString(R.string.v4_folders_builtin)) {
            V4BuiltInFolder.entries.forEachIndexed { index, builtIn ->
                V4ListRow(
                    label = appString(builtIn.labelRes),
                    leading = { V4IconBlock(R.drawable.v4_ic_folder, V4IconTint.Gray) },
                    trailing = V4RowTrailing.Value(appString(R.string.v4_folders_default_tag)),
                    divider = index > 0,
                )
            }
        }
        V4Section(
            title = appString(R.string.v4_folders_mine, data.folders.size, data.limit),
            footer = if (canCreate) appString(R.string.v4_folders_sort_footer) else appString(R.string.v4_folder_limit_reached, data.limit),
        ) {
            order.forEachIndexed { index, folder ->
              // 按分组 id 保持组合身份：拖动换位后手势不被重启。
              androidx.compose.runtime.key(folder.id) {
                val isDragged = index == dragging
                Box(
                    Modifier
                        .zIndex(if (isDragged) 1f else 0f)
                        .offset { IntOffset(0, if (isDragged) dragOffset.roundToInt() else 0) }
                        .background(if (isDragged) V4Theme.colors.bgHover else androidx.compose.ui.graphics.Color.Transparent),
                ) {
                    V4ListRow(
                        label = folder.emoji?.let { "$it ${folder.name}" } ?: folder.name,
                        subtitle = V4ChatFolderRules.summary(ChatFolderDraft.from(folder)),
                        leading = { V4IconBlock(R.drawable.v4_ic_folder, V4IconTint.Indigo) },
                        trailing = if (sorting) null else V4RowTrailing.Chevron,
                        divider = index > 0,
                        modifier = Modifier.heightIn(min = 58.dp).testTag("folder-row-$index"),
                        onClick = if (sorting) null else ({ onEdit(folder) }),
                    )
                    if (sorting) {
                        Box(
                            Modifier
                                .align(Alignment.CenterEnd)
                                .padding(end = 8.dp)
                                .size(44.dp)
                                .testTag("folder-grip-$index")
                                .pointerInput(folder.id) {
                                    detectDragGestures(
                                        onDragStart = {
                                            dragging = order.indexOfFirst { it.id == folder.id }
                                            dragOffset = 0f
                                        },
                                        onDrag = { change, amount ->
                                            if (dragging < 0) return@detectDragGestures
                                            change.consume()
                                            dragOffset += amount.y
                                            val target = V4ChatFolderRules.dragTarget(dragging, dragOffset, latestRowHeightPx, order.size)
                                            if (target != dragging) {
                                                order = V4ChatFolderRules.moving(order, dragging, target)
                                                dragOffset -= (target - dragging) * latestRowHeightPx
                                                dragging = target
                                            }
                                        },
                                        onDragEnd = {
                                            dragging = -1
                                            dragOffset = 0f
                                            val ids = order.map { it.id }
                                            val currentData = latestData
                                            scope.launch {
                                                currentData.manager.reorder(currentData.folders, ids, currentData.limit)
                                                    ?.let { toast.show(currentData.manager.message(it)) }
                                            }
                                        },
                                        onDragCancel = {
                                            dragging = -1
                                            dragOffset = 0f
                                        },
                                    )
                                },
                            contentAlignment = Alignment.Center,
                        ) {
                            V4Icon(R.drawable.v4_ic_grip, contentDescription = null, tint = V4Theme.colors.textTertiary)
                        }
                    }
                }
              }
            }
            V4ListRow(
                label = appString(R.string.v4_folders_new),
                leading = { V4Icon(R.drawable.v4_ic_plus, contentDescription = null, tint = V4Theme.colors.accent) },
                tone = V4RowTone.Accent,
                enabled = canCreate && !sorting,
                divider = order.isNotEmpty(),
                modifier = Modifier.testTag("folders-new"),
                onClick = { onEdit(null) },
            )
        }
    }
}

@Composable
internal fun V4FolderEditPage(
    data: V4FolderData,
    folderId: String?,
    draft: ChatFolderDraft,
    onDraftChange: (ChatFolderDraft) -> Unit,
    toast: V4ToastState,
    onPickChats: (exclude: Boolean) -> Unit,
    onBack: () -> Unit,
    onDone: () -> Unit,
) {
    val scope = rememberCoroutineScope()
    val original = folderId?.let { id -> data.folders.firstOrNull { it.id == id } }
    var nameError by remember { mutableStateOf<String?>(null) }
    var saving by remember { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf(false) }
    val chatsById = data.chats.associateBy { it.roomId }
    fun save() {
        if (saving) return
        V4ChatFolderRules.validate(draft)?.let { issue ->
            if (issue == V4ChatFolderRules.Issue.NameEmpty || issue == V4ChatFolderRules.Issue.NameTooLong) nameError = V4ChatFolderRules.message(issue) else toast.show(V4ChatFolderRules.message(issue))
            return
        }
        saving = true
        scope.launch {
            val failure =
                if (original == null) data.manager.create(draft, data.folders.size, data.limit) else data.manager.update(original, draft, data.limit)
            saving = false
            if (failure == null) onDone() else toast.show(data.manager.message(failure))
            if (failure == V4ChatFolderManager.Failure.NotFound) onDone()
        }
    }
    V4StScaffold(
        title = appString(if (folderId == null) R.string.v4_folder_new_title else R.string.v4_folder_edit_title),
        onBack = onBack,
        modifier = Modifier.testTag("settings-folder-edit-screen"),
        actions = {
            V4RoundButton(onClick = ::save, text = appString(R.string.save), modifier = Modifier.testTag("folder-save"))
        },
    ) {
        V4Section(title = appString(R.string.v4_folder_name), footer = nameError) {
            V4StTextField(
                value = draft.name,
                placeholder = appString(R.string.v4_folder_name_placeholder),
                counter = "${V4ChatFolderRules.length(draft.name.trim())}/${V4ChatFolderRules.NAME_MAX_LENGTH}",
                onValueChange = {
                    nameError = null
                    onDraftChange(draft.copy(name = it))
                },
                testTag = "folder-name",
            )
        }
        V4Section(title = appString(R.string.v4_folder_icon)) {
            V4StTextField(
                value = draft.emoji.orEmpty(),
                placeholder = appString(R.string.v4_folder_icon_placeholder),
                onValueChange = { onDraftChange(draft.copy(emoji = it)) },
                testTag = "folder-emoji",
            )
        }
        V4Section(
            title = appString(R.string.v4_folder_types),
            footer = if (V4ChatFolderRules.hasNoInclusion(draft)) appString(R.string.v4_folder_no_inclusion) else null,
        ) {
            V4ChatFolderRules.includeOptions.forEachIndexed { index, option ->
                V4ListRow(
                    label = appString(option.labelRes),
                    leading = { V4IconBlock(option.iconRes, V4IconTint.Blue) },
                    trailing = V4RowTrailing.Check(draft.includeTypes and option.bit != 0),
                    divider = index > 0,
                    modifier = Modifier.testTag("folder-include-${option.bit}"),
                    onClick = { onDraftChange(draft.copy(includeTypes = V4ChatFolderRules.toggle(draft.includeTypes, option.bit))) },
                )
            }
        }
        V4Section(title = appString(R.string.v4_folder_included_chats), footer = appString(R.string.v4_folder_included_footer)) {
            V4StChatRows(draft.includeRoomIds, chatsById)
            V4ListRow(
                label = appString(R.string.v4_folder_add_chats),
                leading = { V4Icon(R.drawable.v4_ic_plus, contentDescription = null, tint = V4Theme.colors.accent) },
                tone = V4RowTone.Accent,
                divider = draft.includeRoomIds.isNotEmpty(),
                modifier = Modifier.testTag("folder-add-chats"),
                onClick = { onPickChats(false) },
            )
        }
        V4Section(title = appString(R.string.v4_folder_exclude)) {
            V4ChatFolderRules.excludeOptions.forEachIndexed { index, option ->
                V4ListRow(
                    label = appString(option.labelRes),
                    trailing = V4RowTrailing.Check(draft.excludeFlags and option.bit != 0),
                    divider = index > 0,
                    modifier = Modifier.testTag("folder-exclude-${option.bit}"),
                    onClick = { onDraftChange(draft.copy(excludeFlags = V4ChatFolderRules.toggle(draft.excludeFlags, option.bit))) },
                )
            }
            V4StChatRows(draft.excludeRoomIds, chatsById, divider = true)
            V4ListRow(
                label = appString(R.string.v4_folder_add_excluded),
                leading = { V4Icon(R.drawable.v4_ic_plus, contentDescription = null, tint = V4Theme.colors.accent) },
                tone = V4RowTone.Accent,
                divider = true,
                modifier = Modifier.testTag("folder-add-excluded"),
                onClick = { onPickChats(true) },
            )
        }
        if (original != null) {
            V4Section {
                V4ListRow(
                    label = appString(R.string.v4_folder_delete),
                    tone = V4RowTone.Danger,
                    modifier = Modifier.testTag("folder-delete"),
                    onClick = { confirmDelete = true },
                )
            }
        }
    }
    if (confirmDelete && original != null) {
        V4StConfirm(
            title = appString(R.string.v4_folder_delete_title),
            text = appString(R.string.v4_folder_delete_message),
            confirmLabel = appString(R.string.v4_folder_delete),
            confirmTestTag = "folder-delete-confirm",
            onConfirm = {
                scope.launch {
                    val failure = data.manager.delete(original, data.folders, data.limit)
                    if (failure == null || failure == V4ChatFolderManager.Failure.NotFound) onDone()
                    failure?.let { toast.show(data.manager.message(it)) }
                }
            },
            onDismissed = { confirmDelete = false },
        )
    }
}

@Composable
private fun V4StChatRows(ids: List<String>, chats: Map<String, com.redcode.im.androidapp.core.model.ChatSummary>, divider: Boolean = false) {
    ids.forEachIndexed { index, id ->
        val chat = chats[id]
        V4ListRow(
            label = chat?.title ?: id.takeLast(8),
            leading = { V4Avatar(name = chat?.title ?: "?", size = 32.dp, colorIndex = com.redcode.im.androidapp.ui.v4.v4AvatarColorIndex(id)) },
            divider = divider || index > 0,
        )
    }
}

@Composable
internal fun V4FolderPickPage(
    chats: List<com.redcode.im.androidapp.core.model.ChatSummary>,
    selected: List<String>,
    exclude: Boolean,
    onToggle: (String) -> Unit,
    onBack: () -> Unit,
) {
    V4StScaffold(
        title = appString(if (exclude) R.string.v4_folder_excluded_chats else R.string.v4_folder_included_chats),
        onBack = onBack,
        modifier = Modifier.testTag("settings-folder-pick-screen"),
        actions = {
            V4RoundButton(onClick = onBack, text = appString(R.string.v4_folders_sort_done), modifier = Modifier.testTag("folder-pick-done"))
        },
    ) {
        if (chats.isEmpty()) {
            V4EmptyState(title = appString(R.string.v4_folder_picker_empty), icon = R.drawable.v4_ic_chats, modifier = Modifier.padding(top = 40.dp))
        } else {
            V4Section(title = appString(R.string.v4_folder_picker_selected, selected.size)) {
                chats.forEachIndexed { index, chat ->
                    V4ListRow(
                        label = chat.title,
                        subtitle = appString(if (chat.roomType == ChatRoomType.Group) R.string.v4_folder_type_groups else R.string.v4_folder_type_private),
                        leading = { V4Avatar(name = chat.title, size = 36.dp, colorIndex = com.redcode.im.androidapp.ui.v4.v4AvatarColorIndex(chat.roomId)) },
                        trailing = V4RowTrailing.Check(chat.roomId in selected),
                        divider = index > 0,
                        modifier = Modifier.testTag("folder-pick-$index"),
                        onClick = { onToggle(chat.roomId) },
                    )
                }
            }
        }
    }
}

/** 单行输入（原型 `K.field`）：卡片内的输入框 + 可选右侧计数。 */
@Composable
internal fun V4StTextField(
    value: String,
    placeholder: String,
    onValueChange: (String) -> Unit,
    testTag: String,
    counter: String? = null,
) {
    val colors = V4Theme.colors
    Row(Modifier.fillMaxWidth().heightIn(min = 46.dp).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.weight(1f).padding(vertical = 12.dp)) {
            if (value.isEmpty()) Text(placeholder, style = V4Theme.typography.md, color = colors.textTertiary)
            BasicTextField(
                value = value,
                onValueChange = onValueChange,
                singleLine = true,
                textStyle = V4Theme.typography.md.copy(color = colors.text),
                cursorBrush = SolidColor(colors.accent),
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
                modifier = Modifier.fillMaxWidth().testTag(testTag),
            )
        }
        if (counter != null) Text(counter, style = V4Theme.typography.sm, color = colors.textTertiary)
    }
}
