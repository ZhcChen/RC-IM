package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.activity.compose.rememberLauncherForActivityResult
import com.redcode.im.androidapp.core.lifecycle.rememberOwnedViewModel
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.contacts.v4.V4Field
import com.redcode.im.androidapp.feature.contacts.v4.V4Pill
import com.redcode.im.androidapp.feature.contacts.v4.V4StateLabel
import com.redcode.im.androidapp.feature.rooms.GroupManagementUiState
import com.redcode.im.androidapp.feature.rooms.countPendingInvitations
import com.redcode.im.androidapp.feature.rooms.groupMemberName
import com.redcode.im.androidapp.feature.rooms.groupTime
import com.redcode.im.androidapp.feature.rooms.readImage
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4BadgeText
import kotlinx.coroutines.launch

// region 我的群组

@Composable
internal fun V4GroupsDirectoryPage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    var tab by rememberSaveable { mutableStateOf(V4GroupListTab.Joined) }
    var query by rememberSaveable { mutableStateOf("") }
    val mutedIds = uiState.rooms.mapNotNull { room -> room.id.takeIf { context.bridge.chatFor(it)?.isMuted == true } }.toSet()
    val owners by context.viewModel.groupOwners.collectAsStateWithLifecycle()
    val items = V4GroupListItem.items(uiState.rooms, uiState.directoryEntries, context.currentUserId, mutedIds, owners)
    LaunchedEffect(uiState.rooms.map { it.id }) { context.viewModel.loadGroupOwners(uiState.rooms.filter { it.ownerId == null }.map { it.id }) }
    val created = items.filter { it.isOwner }
    val joined = items.filterNot { it.isOwner }
    val pendingInvites = countPendingInvitations(uiState.invitations)
    LaunchedEffect(Unit) { context.viewModel.refreshAll() }
    V4GxScaffold(
        title = appString(R.string.v4_groups_title),
        onBack = context.nav::back,
        modifier = Modifier.testTag("groups-v4-directory"),
        actions = {
            V4RoundButton(
                onClick = { context.nav.push(V4GxRoute.NewPick) },
                icon = R.drawable.v4_ic_plus,
                contentDescription = appString(R.string.create_group),
                modifier = Modifier.testTag("groups-v4-plus"),
            )
        },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            V4Section(modifier = Modifier.padding(top = 4.dp)) {
                V4SettingsRow(R.drawable.v4_ic_users, V4IconTint.Blue, appString(R.string.create_group), onClick = { context.nav.push(V4GxRoute.NewPick) }, modifier = Modifier.testTag("groups-create"))
                V4SettingsRow(
                    R.drawable.v4_ic_link,
                    V4IconTint.Teal,
                    appString(R.string.v4_groups_join_by_link),
                    divider = true,
                    onClick = { context.nav.push(if (V4InviteLinkSupport.isMissing) V4GxRoute.JoinById else V4GxRoute.JoinLink(null)) },
                    modifier = Modifier.testTag("groups-join"),
                )
                V4SettingsRow(
                    R.drawable.v4_ic_inbox,
                    V4IconTint.Orange,
                    appString(R.string.group_invitations),
                    divider = true,
                    trailing = if (pendingInvites > 0) V4RowTrailing.Badge(v4BadgeText(pendingInvites)) else V4RowTrailing.Chevron,
                    onClick = { context.nav.push(V4GxRoute.Invitations) },
                    modifier = Modifier.testTag("groups-invitations"),
                )
            }
            if (items.isNotEmpty()) {
                V4SearchField(query, { query = it }, background = V4Theme.colors.sectionBackground, placeholder = appString(R.string.v4_groups_search_groups), modifier = Modifier.padding(horizontal = 16.dp).testTag("groups-v4-search"))
                Spacer(Modifier.height(10.dp))
                V4SegmentedControl(
                    items =
                        listOf(
                            V4SegmentItem(AppText.string(R.string.v4_groups_tab_joined, joined.size)),
                            V4SegmentItem(AppText.string(R.string.v4_groups_tab_created, created.size)),
                        ),
                    selectedIndex = tab.ordinal,
                    onSelect = { tab = V4GroupListTab.entries[it] },
                    modifier = Modifier.padding(horizontal = 16.dp).testTag("groups-v4-tabs"),
                )
                Spacer(Modifier.height(12.dp))
            }
            val source = V4GroupListItem.filter(if (tab == V4GroupListTab.Created) created else joined, query)
            when {
                uiState.isLoading && items.isEmpty() -> V4Loading(Modifier.fillMaxWidth().padding(top = 40.dp))
                uiState.errorMessage != null && items.isEmpty() ->
                    V4ErrorState(
                        title = appString(R.string.v4_groups_load_failed),
                        text = uiState.errorMessage,
                        actionLabel = appString(R.string.retry),
                        onRetry = context.viewModel::refreshAll,
                        modifier = Modifier.fillMaxWidth().padding(top = 24.dp),
                    )
                items.isEmpty() ->
                    V4GxEmpty(
                        icon = R.drawable.v4_ic_users,
                        title = appString(R.string.v4_groups_empty_title),
                        text = appString(R.string.v4_groups_empty_text),
                        action = appString(R.string.create_group),
                        onAction = { context.nav.push(V4GxRoute.NewPick) },
                        modifier = Modifier.testTag("groups-v4-empty"),
                    )
                source.isEmpty() && query.isNotBlank() -> V4GxEmpty(R.drawable.v4_ic_search, appString(R.string.v4_groups_no_match))
                source.isEmpty() ->
                    V4GxEmpty(
                        icon = if (tab == V4GroupListTab.Created) R.drawable.v4_ic_crown else R.drawable.v4_ic_users,
                        title = appString(if (tab == V4GroupListTab.Created) R.string.v4_groups_empty_created else R.string.v4_groups_empty_joined),
                        text = appString(if (tab == V4GroupListTab.Created) R.string.v4_groups_empty_created_text else R.string.v4_groups_empty_joined_text),
                        action = if (tab == V4GroupListTab.Created) appString(R.string.create_group) else null,
                        onAction = { context.nav.push(V4GxRoute.NewPick) },
                    )
                else -> {
                    V4GxCard(Modifier.testTag("group-list-panel")) {
                        source.forEachIndexed { index, item ->
                            V4GroupDirectoryRow(context, item, divider = index > 0)
                        }
                    }
                    V4GxFooter(appString(R.string.v4_groups_list_footer))
                }
            }
            V4GxBottomSpacer()
        }
    }
}

@Composable
private fun V4GroupDirectoryRow(context: V4GxContext, item: V4GroupListItem, divider: Boolean) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 64.dp)
            .v4GxDivider(divider, colors.separator, 74.dp)
            .clickable(interaction, indication = null, role = Role.Button) { context.onOpenGroupChat(item.room) }
            .padding(horizontal = 14.dp, vertical = 9.dp)
            .testTag("open-group-chat-${item.id}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4CachedAvatar(CachedAvatarKind.Room, item.id, item.room.avatarObjectKey, item.name, context.accessToken, context.avatarCacheRepository, size = 46.dp)
        Column(Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(item.name, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
                if (item.isMuted) V4Icon(R.drawable.v4_ic_mute, contentDescription = null, size = 14.dp, tint = colors.textTertiary)
            }
            Text(
                item.memberCount?.let { AppText.plural(R.plurals.v4_t052_pl_members, it, it) } ?: appString(R.string.group_member_count_unknown),
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                maxLines = 1,
            )
        }
        if (item.isOwner) V4GxTag(appString(R.string.v4_groups_role_owner), V4GxTagKind.Owner)
        V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = 14.dp, tint = colors.textTertiary)
    }
}

// endregion

// region 建群（选人 → 群信息）

/** 选人页的联系人显示名：备注优先。 */
internal fun Contact.v4GroupName(): String = remark?.trim()?.takeIf { it.isNotEmpty() } ?: displayName

@Composable
internal fun V4NewGroupPickPage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    var query by rememberSaveable { mutableStateOf("") }
    LaunchedEffect(Unit) { if (uiState.groupName.isEmpty() && uiState.selectedMemberIds.isEmpty()) context.viewModel.resetCreateDraft() }
    val contacts = uiState.contacts.sortedWith(compareBy(V4Text.sortKey) { it.v4GroupName() })
    val filtered = contacts.filter { V4CreateGroupRules.matches(it, query) }
    val selected = contacts.filter { it.userId in uiState.selectedMemberIds }
    V4GxScaffold(
        title = appString(R.string.v4_groups_new_title),
        subtitle = AppText.string(R.string.v4_groups_new_selected, selected.size, V4CreateGroupRules.MEMBER_LIMIT),
        onBack = context.nav::back,
        modifier = Modifier.testTag("create-group-panel"),
        actions = {
            V4RoundButton(
                onClick = { if (selected.isNotEmpty()) context.nav.push(V4GxRoute.NewInfo) },
                text = appString(R.string.v4_groups_next),
                modifier = Modifier.testTag("groups-new-next"),
            )
        },
    ) {
        V4GxPickStrip(
            selected = selected.map { Triple(it.userId, it.v4GroupName(), it.avatarObjectKey) },
            placeholder = appString(R.string.v4_groups_pick_new_placeholder),
            accessToken = context.accessToken,
            avatarCacheRepository = context.avatarCacheRepository,
            onRemove = context.viewModel::toggleCreateMember,
        )
        V4SearchField(query, { query = it }, background = V4Theme.colors.sectionBackground, placeholder = appString(R.string.v4_groups_search_people), modifier = Modifier.padding(horizontal = 16.dp).testTag("group-member-search"))
        Spacer(Modifier.height(8.dp))
        V4ContactPickList(
            context = context,
            contacts = filtered,
            emptyTitle = if (contacts.isEmpty()) appString(R.string.no_contacts) else appString(R.string.no_matching_contacts),
            emptyText = if (contacts.isEmpty()) appString(R.string.add_friends_before_group) else null,
            isChecked = { it.userId in uiState.selectedMemberIds },
            isDisabled = { false },
            onToggle = { contact ->
                if (contact.userId in uiState.selectedMemberIds || uiState.selectedMemberIds.size < V4CreateGroupRules.MEMBER_LIMIT - 1) {
                    context.viewModel.toggleCreateMember(contact.userId)
                }
            },
            sectionTitle = AppText.string(R.string.v4_groups_contacts_count, contacts.size),
        )
    }
}

/** 联系人多选列表（建群 / 添加成员共用）。 */
@Composable
private fun V4ContactPickList(
    context: V4GxContext,
    contacts: List<Contact>,
    emptyTitle: String,
    emptyText: String?,
    isChecked: (Contact) -> Boolean,
    isDisabled: (Contact) -> Boolean,
    onToggle: (Contact) -> Unit,
    sectionTitle: String,
    disabledSubtitle: String? = null,
) {
    val colors = V4Theme.colors
    if (contacts.isEmpty()) {
        V4GxEmpty(R.drawable.v4_ic_users, emptyTitle, text = emptyText)
        return
    }
    LazyColumn(Modifier.fillMaxSize()) {
        item { V4GxSectionTitle(sectionTitle) }
        itemsIndexed(contacts, key = { _, c -> c.userId }) { index, contact ->
            val disabled = isDisabled(contact)
            val checked = isChecked(contact)
            val shape =
                RoundedCornerShape(
                    topStart = if (index == 0) 12.dp else 0.dp,
                    topEnd = if (index == 0) 12.dp else 0.dp,
                    bottomStart = if (index == contacts.lastIndex) 12.dp else 0.dp,
                    bottomEnd = if (index == contacts.lastIndex) 12.dp else 0.dp,
                )
            Row(
                Modifier
                    .padding(horizontal = 16.dp)
                    .fillMaxWidth()
                    .background(colors.sectionBackground, shape)
                    .v4GxDivider(index > 0, colors.separator, 104.dp)
                    .clickable(remember { MutableInteractionSource() }, indication = null, enabled = !disabled, role = Role.Checkbox) { onToggle(contact) }
                    .padding(horizontal = 14.dp, vertical = 8.dp)
                    .testTag("group-member-toggle-${contact.userId}"),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Box(Modifier.size(24.dp), contentAlignment = Alignment.Center) {
                    if (disabled) {
                        Box(Modifier.size(22.dp).background(colors.textTertiary.copy(alpha = 0.35f), CircleShape))
                    } else {
                        V4GxCheck(checked)
                    }
                }
                V4CachedAvatar(CachedAvatarKind.User, contact.userId, contact.avatarObjectKey, contact.v4GroupName(), context.accessToken, context.avatarCacheRepository, size = 42.dp)
                Column(Modifier.weight(1f)) {
                    Text(contact.v4GroupName(), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = if (disabled) colors.textTertiary else colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    val sub = if (disabled) disabledSubtitle else contact.accountName.takeIf { it.isNotBlank() }?.let { "@$it" }
                    if (sub != null) Text(sub, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
        }
        item { V4GxBottomSpacer() }
    }
}

@Composable
internal fun V4NewGroupInfoPage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    val androidContext = LocalContext.current
    val scope = rememberCoroutineScope()
    var avatar by remember { mutableStateOf<AttachmentUploadPayload?>(null) }
    var avatarBitmap by remember { mutableStateOf<androidx.compose.ui.graphics.ImageBitmap?>(null) }
    var nameError by remember { mutableStateOf<String?>(null) }
    val picker =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) {
                scope.launch {
                    runCatchingCancellable { readImage(androidContext, uri) }.onSuccess { file ->
                        avatar = file
                        avatarBitmap =
                            kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                                runCatching {
                                    val bounds = android.graphics.BitmapFactory.Options().apply { inJustDecodeBounds = true }
                                    android.graphics.BitmapFactory.decodeByteArray(file.bytes, 0, file.bytes.size, bounds)
                                    if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return@runCatching null
                                    var sample = 1
                                    while (bounds.outWidth / sample > 512 || bounds.outHeight / sample > 512) sample *= 2
                                    android.graphics.BitmapFactory.decodeByteArray(
                                        file.bytes,
                                        0,
                                        file.bytes.size,
                                        android.graphics.BitmapFactory.Options().apply { inSampleSize = sample },
                                    )?.asImageBitmap()
                                }.getOrNull()
                            }
                    }.onFailure { context.toast.show(AppText.string(R.string.scan_image_read_failed)) }
                }
            }
        }
    val selected = uiState.contacts.filter { it.userId in uiState.selectedMemberIds }
    V4GxFeedback(context, info = null, error = uiState.errorMessage)
    fun create() {
        V4CreateGroupRules.validate(uiState.groupName, selected.size)?.let { problem ->
            if (problem == V4CreateGroupRules.Problem.NoMembers) context.toast.show(AppText.string(problem.messageRes)) else nameError = AppText.string(problem.messageRes)
            return
        }
        val pickedAvatar = avatar
        context.viewModel.createGroup { room ->
            // 019 FR-034：有人改发邀请或被拒时提示；随后进入群聊会关闭本页，所以用系统 Toast。
            com.redcode.im.androidapp.data.rooms.GroupCreateOutcomes.take(room.id)?.noticeLines()?.takeIf { it.isNotEmpty() }?.let { lines ->
                android.widget.Toast.makeText(androidContext, lines.joinToString("\n"), android.widget.Toast.LENGTH_LONG).show()
            }
            if (pickedAvatar != null) context.viewModel.uploadRoomAvatar(room.id, pickedAvatar) { }
            context.onOpenGroupChat(room)
        }
    }
    V4GxScaffold(
        title = appString(R.string.v4_groups_new_info_title),
        onBack = context.nav::back,
        modifier = Modifier.testTag("create-group-info"),
        actions = {
            V4RoundButton(onClick = { if (!uiState.isSubmitting) create() }, text = appString(R.string.v4_groups_new_create), modifier = Modifier.testTag("create-group-submit"))
        },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            Box(Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 18.dp), contentAlignment = Alignment.Center) {
                Box(
                    Modifier.size(96.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { picker.launch(arrayOf("image/*")) }.testTag("group-avatar-picker"),
                    contentAlignment = Alignment.Center,
                ) {
                    val bitmap = avatarBitmap
                    if (bitmap != null) {
                        V4Avatar(uiState.groupName.ifBlank { "G" }, size = 96.dp, image = androidx.compose.ui.graphics.painter.BitmapPainter(bitmap))
                    } else {
                        Box(Modifier.size(96.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
                            V4Icon(R.drawable.v4_ic_camera, contentDescription = appString(R.string.update_group_avatar), size = 34.dp, tint = colors.accent)
                        }
                    }
                }
            }
            V4Field(
                value = uiState.groupName,
                onValueChange = {
                    nameError = null
                    context.viewModel.onGroupNameChange(it.take(V4CreateGroupRules.NAME_LIMIT))
                },
                label = appString(R.string.group_name),
                placeholder = appString(R.string.v4_groups_new_name_placeholder),
                suffix = "${uiState.groupName.length}/${V4CreateGroupRules.NAME_LIMIT}",
                hint = appString(R.string.v4_groups_new_name_hint),
                error = nameError,
                fieldTag = "group-name-input",
                modifier = Modifier.padding(horizontal = 16.dp),
            )
            Spacer(Modifier.height(14.dp))
            V4Field(
                value = uiState.groupDescription,
                onValueChange = { context.viewModel.onGroupDescriptionChange(it.take(V4CreateGroupRules.DESCRIPTION_LIMIT)) },
                label = appString(R.string.v4_groups_new_desc_label),
                placeholder = appString(R.string.v4_groups_new_desc_placeholder),
                suffix = "${uiState.groupDescription.length}/${V4CreateGroupRules.DESCRIPTION_LIMIT}",
                singleLine = false,
                minLines = 2,
                imeAction = ImeAction.Default,
                fieldTag = "group-description-input",
                modifier = Modifier.padding(horizontal = 16.dp),
            )
            V4GxSectionTitle(AppText.string(R.string.v4_groups_new_members, selected.size + 1), Modifier.padding(top = 8.dp))
            V4GxCard {
                val me = uiState.contacts.firstOrNull { it.userId == context.currentUserId }
                V4ListRow(
                    label = appString(R.string.v4_groups_new_you_owner),
                    leading = { V4Avatar(me?.v4GroupName() ?: "Yo", size = 36.dp) },
                )
                selected.forEach { contact ->
                    V4ListRow(
                        label = contact.v4GroupName(),
                        subtitle = contact.accountName.takeIf { it.isNotBlank() }?.let { "@$it" },
                        divider = true,
                        leading = { V4CachedAvatar(CachedAvatarKind.User, contact.userId, contact.avatarObjectKey, contact.v4GroupName(), context.accessToken, context.avatarCacheRepository, size = 36.dp) },
                    )
                }
            }
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 通过链接加入

@Composable
internal fun V4JoinByLinkPage(context: V4GxContext, initialCode: String?) {
    val colors = V4Theme.colors
    val joinViewModel = rememberOwnedViewModel(initialCode) { V4GroupJoinByLinkViewModel(context.inviteLinks, context.roomRepository, initialCode) }
    val state by joinViewModel.uiState.collectAsStateWithLifecycle()
    val clipboard = LocalClipboard.current
    var input by rememberSaveable { mutableStateOf("") }
    LaunchedEffect(Unit) {
        if (state.code != null && state.phase == V4JoinByLinkUiState.Phase.Idle) joinViewModel.load()
        if (state.code == null && input.isEmpty()) {
            // 进入时剪贴板里是邀请链接则自动填入（不自动查询）。
            val text = runCatching { clipboard.getClipEntry()?.clipData?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.text?.toString() }.getOrNull()
            if (text != null && V4InviteLinkCode.code(text) != null) input = text.trim()
        }
    }
    LaunchedEffect(state.justJoined) {
        if (state.justJoined) {
            context.toast.show(AppText.string(R.string.v4_groups_join_done))
            context.viewModel.refreshAll()
            joinViewModel.consumeJustJoined()
        }
    }
    fun submit() {
        val text = input.trim()
        if (v4LooksLikeGroupId(text)) {
            context.viewModel.onJoinGroupIdChange(text)
            context.viewModel.refreshJoinStatus()
            context.nav.replace(V4GxRoute.JoinById)
            return
        }
        joinViewModel.submitInput(text)
    }
    fun openChat() {
        val preview = state.preview
        val roomId = state.roomId ?: return
        val room = context.viewModel.uiState.value.rooms.firstOrNull { it.id == roomId } ?: RoomInfo(id = roomId, name = preview?.room?.name.orEmpty(), avatarUrl = null)
        context.onOpenGroupChat(room)
    }
    val joinState = state.joinState
    V4GxScaffold(
        title = appString(R.string.group_join_title),
        onBack = context.nav::back,
        modifier = Modifier.testTag("groups-join-link"),
        foot =
            when {
                state.code == null ->
                    ({
                        V4GxButton(appString(R.string.group_join_lookup), ::submit, Modifier.fillMaxWidth().testTag("groups-join-link-submit"), large = true, enabled = input.isNotBlank())
                    })
                joinState != null ->
                    ({
                        val enabled = joinState.action != V4InviteJoinState.Action.None
                        V4GxButton(
                            text = appString(joinState.buttonRes),
                            onClick = {
                                if (joinState.action == V4InviteJoinState.Action.OpenChat) openChat() else joinViewModel.performPrimary()
                            },
                            modifier = Modifier.fillMaxWidth().testTag("groups-join-primary"),
                            kind = if (enabled) V4GxButtonKind.Primary else V4GxButtonKind.Neutral,
                            enabled = enabled,
                            large = true,
                            loading = state.isSubmitting,
                        )
                    })
                else -> null
            },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            when (val phase = state.phase) {
                V4JoinByLinkUiState.Phase.Idle ->
                    if (state.code == null) {
                        V4Field(
                            value = input,
                            onValueChange = {
                                input = it
                                joinViewModel.clearInvalid()
                            },
                            label = appString(R.string.v4_groups_join_link_label),
                            placeholder = appString(R.string.v4_groups_join_link_placeholder),
                            hint = appString(R.string.v4_groups_join_link_hint),
                            error = if (state.inputInvalid) appString(R.string.v4_groups_join_link_invalid) else null,
                            imeAction = ImeAction.Go,
                            onImeAction = ::submit,
                            fieldTag = "groups-join-link-input",
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
                        )
                    }
                V4JoinByLinkUiState.Phase.Loading -> V4Loading(Modifier.fillMaxWidth().padding(top = 60.dp))
                is V4JoinByLinkUiState.Phase.Failed ->
                    when (phase.error) {
                        V4InviteJoinError.NotFound ->
                            V4GxEmpty(R.drawable.v4_ic_link, appString(R.string.v4_groups_join_not_found_title), text = appString(R.string.v4_groups_join_not_found_text), modifier = Modifier.testTag("groups-join-not-found"))
                        V4InviteJoinError.Unsupported ->
                            V4GxEmpty(
                                R.drawable.v4_ic_link,
                                appString(R.string.v4_groups_join_unsupported),
                                action = appString(R.string.v4_groups_join_by_group_id),
                                onAction = { context.nav.replace(V4GxRoute.JoinById) },
                                modifier = Modifier.testTag("groups-join-unsupported"),
                            )
                        else ->
                            V4ErrorState(
                                title = appString(R.string.v4_groups_join_load_failed),
                                text = phase.error.message,
                                actionLabel = appString(R.string.retry),
                                onRetry = joinViewModel::load,
                                modifier = Modifier.fillMaxWidth().padding(top = 24.dp).testTag("groups-join-error"),
                            )
                    }
                is V4JoinByLinkUiState.Phase.Ready -> {
                    val room = phase.preview.room
                    if (phase.state.showsRoom && room != null) {
                        V4GxCard(Modifier.padding(top = 8.dp).testTag("groups-join-card")) {
                            Column(Modifier.fillMaxWidth().padding(start = 20.dp, end = 20.dp, top = 24.dp, bottom = 20.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                                V4GxRemoteAvatar(room.name, room.id ?: phase.preview.code, room.avatarUrl, 84.dp)
                                Text(room.name, style = V4Theme.typography.xl.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 14.dp, bottom = 4.dp).testTag("groups-join-name"))
                                Text(AppText.plural(R.plurals.v4_t052_pl_members, room.memberCount, room.memberCount), style = V4Theme.typography.sm, color = colors.textSecondary)
                            }
                        }
                        Spacer(Modifier.height(14.dp))
                    } else {
                        Spacer(Modifier.height(8.dp))
                    }
                    V4GxStatusBanner(phase.state)
                    state.notice?.let {
                        Text(it, style = V4Theme.typography.sm, color = colors.danger, textAlign = TextAlign.Center, modifier = Modifier.fillMaxWidth().padding(16.dp).testTag("groups-join-notice"))
                    }
                }
            }
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 添加成员

@Composable
internal fun V4AddMembersPage(context: V4GxContext, uiState: GroupManagementUiState) {
    var query by rememberSaveable { mutableStateOf("") }
    LaunchedEffect(Unit) { context.viewModel.resetInviteSelection() }
    V4GxFeedback(context, uiState.infoMessage, uiState.errorMessage)
    val memberIds = uiState.members.map { it.userId }.toSet()
    val contacts =
        uiState.contacts
            .filter { it.userId != context.currentUserId }
            .sortedWith(compareBy<Contact> { it.userId in memberIds }.thenBy(V4Text.sortKey) { it.v4GroupName() })
    val filtered = contacts.filter { V4CreateGroupRules.matches(it, query) }
    val selected = contacts.filter { it.userId in uiState.inviteSelection }
    val needsApproval = uiState.settings?.settings?.inviteRequiresApproval == true
    val role = V4GroupPermissions.viewerRole(context.currentUserId, uiState.selectedRoom, uiState.admins.map { it.adminId }.toSet(), uiState.members)
    val viaApproval = needsApproval && !role.isManager
    V4GxScaffold(
        title = appString(R.string.v4_groups_add_members),
        subtitle = AppText.string(R.string.v4_groups_new_selected, selected.size, V4CreateGroupRules.MEMBER_LIMIT),
        onBack = context.nav::back,
        modifier = Modifier.testTag("groups-add-members"),
        foot = {
            V4GxButton(
                text = AppText.string(if (viaApproval) R.string.v4_groups_submit_invite_count else R.string.v4_groups_add_count, selected.size),
                onClick = context.viewModel::createInvitations,
                modifier = Modifier.fillMaxWidth().testTag("groups-add-submit"),
                enabled = selected.isNotEmpty(),
                large = true,
                loading = uiState.isSubmitting,
            )
        },
    ) {
        if (viaApproval) {
            Row(
                Modifier.padding(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 4.dp).fillMaxWidth().background(V4Theme.colors.accentSoft, RoundedCornerShape(12.dp)).padding(12.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                V4Icon(R.drawable.v4_ic_shield, contentDescription = null, size = 18.dp, tint = V4Theme.colors.accent)
                Text(appString(R.string.v4_groups_add_needs_approval), style = V4Theme.typography.sm, color = V4Theme.colors.textSecondary)
            }
        }
        V4GxPickStrip(
            selected = selected.map { Triple(it.userId, it.v4GroupName(), it.avatarObjectKey) },
            placeholder = appString(R.string.v4_groups_pick_add_placeholder),
            accessToken = context.accessToken,
            avatarCacheRepository = context.avatarCacheRepository,
            onRemove = context.viewModel::toggleInviteMember,
        )
        V4SearchField(query, { query = it }, background = V4Theme.colors.sectionBackground, placeholder = appString(R.string.v4_groups_search_people), modifier = Modifier.padding(horizontal = 16.dp))
        Spacer(Modifier.height(8.dp))
        V4ContactPickList(
            context = context,
            contacts = filtered,
            emptyTitle = if (contacts.isEmpty()) appString(R.string.no_contacts) else appString(R.string.no_matching_contacts),
            emptyText = null,
            isChecked = { it.userId in uiState.inviteSelection },
            isDisabled = { it.userId in memberIds },
            onToggle = { context.viewModel.toggleInviteMember(it.userId) },
            sectionTitle = AppText.string(R.string.v4_groups_contacts_count, contacts.size),
            disabledSubtitle = appString(R.string.v4_groups_already_member),
        )
    }
}

// endregion

// region 加群申请

@Composable
internal fun V4JoinRequestsPage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    var handledTab by rememberSaveable { mutableStateOf(false) }
    V4GxFeedback(context, uiState.infoMessage, uiState.errorMessage)
    LaunchedEffect(Unit) { context.viewModel.refreshJoinRequests() }
    val pending = uiState.joinRequests.filter { it.status == JoinRequestStatus.Pending }
    val handled = uiState.joinRequests.filter { it.status != JoinRequestStatus.Pending }
    val reviewMode = uiState.settings?.settings?.joinApprovalRequired == true
    V4GxScaffold(
        title = appString(R.string.join_requests),
        onBack = context.nav::back,
        modifier = Modifier.testTag("group-join-requests-screen"),
        actions = {
            if (pending.size > 1 && !handledTab) {
                V4RoundButton(onClick = context.viewModel::approveAllJoinRequests, text = appString(R.string.v4_groups_approve_all), modifier = Modifier.testTag("groups-approve-all"))
            }
        },
    ) {
        V4SegmentedControl(
            items = listOf(V4SegmentItem(AppText.string(R.string.v4_groups_pending_count, pending.size), badge = pending.size.takeIf { it > 0 }?.let(::v4BadgeText)), V4SegmentItem(appString(R.string.v4_groups_handled))),
            selectedIndex = if (handledTab) 1 else 0,
            onSelect = { handledTab = it == 1 },
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp),
        )
        V4GxFooter(appString(if (reviewMode) R.string.v4_groups_requests_mode_review else R.string.v4_groups_requests_mode_open))
        val list = if (handledTab) handled else pending
        if (list.isEmpty()) {
            V4GxEmpty(
                R.drawable.v4_ic_user_check,
                appString(if (handledTab) R.string.v4_groups_requests_empty_done else R.string.v4_groups_requests_empty),
                text = if (handledTab) null else appString(R.string.v4_groups_requests_empty_text),
            )
            return@V4GxScaffold
        }
        LazyColumn(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            itemsIndexed(list, key = { _, r -> r.id }) { _, request ->
                val name = groupMemberName(uiState, request.applicantId)
                V4GxCard(Modifier.testTag("group-join-request-${request.id}")) {
                    Column(Modifier.padding(14.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                            V4Avatar(name.filter { it.isLetterOrDigit() || it.isWhitespace() }, size = 42.dp, colorIndex = com.redcode.im.androidapp.ui.v4.v4AvatarColorIndex(request.applicantId))
                            Column(Modifier.weight(1f)) {
                                Text(name, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                Text(groupTime(request.createdAt), style = V4Theme.typography.xs, color = colors.textTertiary)
                            }
                            if (request.status != JoinRequestStatus.Pending) {
                                V4StateLabel(
                                    appString(if (request.status == JoinRequestStatus.Approved) R.string.v4_groups_approved else R.string.group_request_rejected),
                                    ok = request.status == JoinRequestStatus.Approved,
                                    muted = request.status != JoinRequestStatus.Approved,
                                )
                            }
                        }
                        request.message?.takeIf { it.isNotBlank() }?.let { message ->
                            Text(
                                message,
                                style = V4Theme.typography.md,
                                color = colors.text,
                                modifier = Modifier.padding(top = 10.dp).background(colors.bgSecondary, RoundedCornerShape(topStart = 4.dp, topEnd = 14.dp, bottomStart = 14.dp, bottomEnd = 14.dp)).padding(horizontal = 12.dp, vertical = 8.dp),
                            )
                        }
                        if (request.status == JoinRequestStatus.Pending) {
                            Row(Modifier.fillMaxWidth().padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                V4GxButton(appString(R.string.decline), { context.viewModel.reviewJoinRequest(request, false) }, Modifier.weight(1f).testTag("group-reject-request-${request.id}"), kind = V4GxButtonKind.Neutral, enabled = !uiState.isSubmitting)
                                V4GxButton(appString(R.string.v4_groups_approve), { context.viewModel.reviewJoinRequest(request, true) }, Modifier.weight(1f).testTag("group-accept-request-${request.id}"), enabled = !uiState.isSubmitting)
                            }
                        }
                    }
                }
            }
            item { V4GxBottomSpacer() }
        }
    }
}

// endregion

// region 转让群主

@Composable
internal fun V4TransferPage(context: V4GxContext, uiState: GroupManagementUiState) {
    var query by rememberSaveable { mutableStateOf("") }
    var target by remember { mutableStateOf<V4GroupMemberRow?>(null) }
    var transferring by remember { mutableStateOf(false) }
    V4GxFeedback(context, uiState.infoMessage, uiState.errorMessage)
    val room = uiState.selectedRoom
    LaunchedEffect(room?.ownerId, transferring) {
        // 转让成功后群主变化：回到群资料。
        if (transferring && room != null && room.ownerId != context.currentUserId) {
            transferring = false
            context.nav.popTo(V4GxRoute.Profile)
        }
    }
    val rows =
        V4GroupMemberRow.rows(
            members = uiState.members,
            ownerId = room?.ownerId,
            adminIds = uiState.admins.map { it.adminId }.toSet(),
            remarks = uiState.memberRemarks,
            mutedUserIds = uiState.mutes.filter { it.isActive }.map { it.userId }.toSet(),
            currentUserId = context.currentUserId,
        ).filter { !it.isSelf && it.role != GroupMemberRole.Owner && V4GroupMemberRow.matches(it, query) }
    V4GxScaffold(
        title = appString(R.string.v4_groups_transfer_title),
        onBack = context.nav::back,
        modifier = Modifier.testTag("groups-transfer"),
        overlay = {
            V4Alert(
                visible = target != null,
                title = appString(R.string.v4_groups_transfer_title),
                text = target?.let { AppText.string(R.string.group_transfer_warning, it.title) },
                confirmLabel = appString(R.string.transfer_ownership),
                danger = true,
                confirmTestTag = "groups-transfer-confirm",
                onConfirm = {
                    target?.let {
                        transferring = true
                        context.viewModel.transferOwnerTo(it.userId)
                    }
                    target = null
                },
                onDismiss = { target = null },
            )
        },
    ) {
        V4SearchField(query, { query = it }, background = V4Theme.colors.sectionBackground, placeholder = appString(R.string.v4_groups_search_members), modifier = Modifier.padding(horizontal = 16.dp))
        LazyColumn(Modifier.fillMaxSize()) {
            item { V4GxSectionTitle(appString(R.string.v4_groups_transfer_pick)) }
            itemsIndexed(rows, key = { _, r -> r.userId }) { index, row ->
                val shape =
                    RoundedCornerShape(
                        topStart = if (index == 0) 12.dp else 0.dp,
                        topEnd = if (index == 0) 12.dp else 0.dp,
                        bottomStart = if (index == rows.lastIndex) 12.dp else 0.dp,
                        bottomEnd = if (index == rows.lastIndex) 12.dp else 0.dp,
                    )
                Box(Modifier.padding(horizontal = 16.dp).background(V4Theme.colors.sectionBackground, shape)) {
                    V4GxMemberRow(row, context.accessToken, context.avatarCacheRepository, divider = index > 0, onClick = { target = row }, modifier = Modifier.testTag("groups-transfer-${row.userId}"))
                }
            }
            item { V4GxFooter(appString(R.string.v4_groups_transfer_foot)) }
            item { V4GxBottomSpacer() }
        }
    }
}

// endregion

/** 打开系统分享面板（文本）。 */
internal fun android.content.Context.v4ShareText(text: String, title: String) {
    val intent =
        android.content.Intent(android.content.Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(android.content.Intent.EXTRA_TEXT, text)
        }
    runCatching { startActivity(android.content.Intent.createChooser(intent, title).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)) }
}
