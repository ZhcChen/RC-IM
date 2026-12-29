package com.redcode.im.androidapp.feature.contacts

import android.content.ClipData
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.ClipEntry
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.ContactRelation
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.resolveContactRelation
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.settings.v4.V4AcctField
import com.redcode.im.androidapp.feature.settings.v4.V4AcctFootButton
import com.redcode.im.androidapp.feature.settings.v4.V4AcctNote
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Sheet
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlinx.coroutines.launch

/**
 * 扫码名片（v4 外观，原型 `scan/user/<id>`，011 T031；版式参照 v4 资料页）：头像 96 + 名称 + @账号（点按复制）+ 签名，
 * 按关系显示主操作（发消息 / 加好友 / 已发送 / 接受与拒绝），好友可改备注、删除好友，非本人可举报。
 * 关系判定、好友申请、备注与删除沿用 v3 的 [ContactsViewModel] 与扫码结果参数；原型的取景页底部卡片仍为整页名片。
 */
@Composable
fun ContactProfileScreen(
    contact: Contact,
    viewModel: ContactsViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    onOpenPrivateChat: () -> Unit,
    onOpenReport: () -> Unit,
    onDeleted: () -> Unit,
    onContactUpdated: (Contact) -> Unit,
    isFriend: Boolean? = true,
    isSendingFriendRequest: Boolean = false,
    friendRequestSent: Boolean = false,
    friendRequestError: String? = null,
    onSendFriendRequest: (() -> Unit)? = { viewModel.addContact(contact) },
    currentUserId: String = "",
    relationOverride: ContactRelation? = null,
    onRespondRequest: (String, Boolean) -> Unit = { requestId, accept -> viewModel.respondRequest(requestId, accept) },
) {
    val colors = V4Theme.colors
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val relation =
        v4ScanCardRelation(
            resolved = resolveContactRelation(
                userId = contact.userId,
                currentUserId = currentUserId,
                contacts = uiState.contacts,
                incomingRequests = uiState.incomingRequests,
                outgoingRequests = uiState.outgoingRequests,
            ),
            isFriend = isFriend,
            override = relationOverride,
        )
    val friend = relation == ContactRelation.Friend
    val incomingRequestId =
        uiState.incomingRequests.firstOrNull {
            it.counterpartyUserId == contact.userId && it.status == FriendRequestStatus.Pending
        }?.id
    var remarkEditorVisible by remember { mutableStateOf(false) }
    var remarkDraft by remember(contact.userId) { mutableStateOf(contact.remark.orEmpty()) }
    var deleteConfirmVisible by remember { mutableStateOf(false) }
    val clipboard = LocalClipboard.current
    val clipboardScope = rememberCoroutineScope()

    V4AcctScaffold(
        title = appString(R.string.contact_profile),
        onBack = onBack,
        modifier = Modifier.testTag("contact-profile-screen"),
        backTag = "contact-profile-back",
        overlay = {
            if (friend && remarkEditorVisible) {
                V4OverlayHost(onDismissed = { remarkEditorVisible = false }) { visible, dismiss ->
                    V4Sheet(
                        visible = visible,
                        onDismiss = { if (!uiState.isUpdatingRemark) dismiss() },
                        modifier = Modifier.testTag("contact-remark-sheet"),
                        title = appString(R.string.edit_remark),
                    ) {
                        V4AcctField(
                            value = remarkDraft,
                            onValueChange = { remarkDraft = v4ScanCardRemarkDraft(it) },
                            tag = "contact-remark-input",
                            label = appString(R.string.remark),
                            hint = appString(R.string.visible_only_to_you),
                            error = uiState.errorMessage,
                            errorTag = "contact-remark-error",
                        )
                        V4AcctFootButton(
                            text = appString(if (uiState.isUpdatingRemark) R.string.saving else R.string.save),
                            onClick = {
                                viewModel.updateRemark(contact, remarkDraft) { updated ->
                                    onContactUpdated(updated)
                                    dismiss()
                                }
                            },
                            tag = "contact-remark-save",
                            enabled = !uiState.isUpdatingRemark,
                        )
                    }
                }
            }
            if (friend && deleteConfirmVisible) {
                V4OverlayHost(onDismissed = { deleteConfirmVisible = false }) { visible, dismiss ->
                    V4Alert(
                        visible = visible,
                        title = appString(R.string.delete_friend_title, contact.displayName),
                        text = appString(R.string.delete_friend_description),
                        confirmLabel = appString(R.string.delete_friend),
                        cancelLabel = appString(R.string.cancel),
                        danger = true,
                        confirmTestTag = "contact-delete-confirm",
                        onConfirm = { viewModel.deleteFriend(contact) { onDeleted() } },
                        onDismiss = dismiss,
                    )
                }
            }
        },
    ) {
        // 名片（原型 `.ct-card`）
        Column(
            Modifier
                .padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 14.dp)
                .fillMaxWidth()
                .background(colors.sectionBackground, V4Theme.shapes.lg)
                .padding(horizontal = 20.dp, vertical = 24.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            V4CachedAvatar(
                kind = CachedAvatarKind.User,
                entityId = contact.userId,
                objectKey = contact.avatarObjectKey,
                avatarUrl = contact.avatarUrl,
                name = contact.displayName,
                token = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                size = 96.dp,
            )
            Text(
                contact.displayName,
                style = V4Theme.typography.xl.copy(fontWeight = FontWeight.Bold),
                color = colors.text,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(top = 12.dp),
            )
            v4ScanCardHandle(contact.accountName)?.let { handle ->
                Row(
                    Modifier
                        .padding(top = 4.dp)
                        .clip(V4Theme.shapes.full)
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) {
                            clipboardScope.launch {
                                clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("plain text", contact.accountName)))
                            }
                        }
                        .padding(horizontal = 10.dp, vertical = 4.dp)
                        .testTag("contact-profile-account-id"),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Text(handle, style = V4Theme.typography.md, color = colors.link, maxLines = 1)
                    V4Icon(R.drawable.v4_ic_copy, contentDescription = appString(R.string.g2_copy_id), size = 16.dp, tint = colors.textSecondary)
                }
            }
            contact.signature?.takeIf { it.isNotBlank() }?.let { signature ->
                Text(
                    signature,
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(top = 6.dp),
                )
            }
        }
        // 主操作（原型 `.kfoot`）
        Column(Modifier.fillMaxWidth().testTag("contact-profile-actions-dock")) {
            when (v4ScanCardAction(relation, friendRequestSent)) {
                V4ScanCardAction.Message ->
                    V4AcctFootButton(appString(R.string.send_message), onOpenPrivateChat, "contact-profile-message", enabled = !uiState.isSubmitting)
                V4ScanCardAction.AddFriend -> {
                    V4AcctNote(appString(R.string.v4_ct_profile_stranger_note))
                    V4AcctFootButton(
                        appString(R.string.add_friend),
                        { onSendFriendRequest?.invoke() },
                        "contact-profile-add-friend",
                        enabled = !isSendingFriendRequest && onSendFriendRequest != null,
                    )
                }
                V4ScanCardAction.RequestSent ->
                    V4AcctFootButton(
                        appString(R.string.friend_request_sent),
                        {},
                        if (relation == ContactRelation.None) "contact-profile-add-friend" else "contact-profile-request-sent",
                        enabled = false,
                        kind = V4ButtonKind.Secondary,
                    )
                V4ScanCardAction.Respond -> {
                    V4AcctFootButton(
                        appString(R.string.accept),
                        { incomingRequestId?.let { onRespondRequest(it, true) } },
                        "contact-profile-accept",
                        enabled = incomingRequestId != null && !uiState.isSubmitting,
                    )
                    V4AcctFootButton(
                        appString(R.string.decline),
                        { incomingRequestId?.let { onRespondRequest(it, false) } },
                        "contact-profile-decline",
                        enabled = incomingRequestId != null && !uiState.isSubmitting,
                        kind = V4ButtonKind.Secondary,
                    )
                }
                V4ScanCardAction.None -> Unit
            }
        }
        if (!friend) {
            friendRequestError?.let { message ->
                Text(
                    message,
                    style = V4Theme.typography.sm,
                    color = colors.danger,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 24.dp, vertical = 6.dp).testTag("contact-profile-friend-request-error"),
                )
            }
        }
        uiState.errorMessage?.takeIf { !remarkEditorVisible }?.let { message ->
            Text(
                message,
                style = V4Theme.typography.sm,
                color = colors.danger,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 24.dp, vertical = 6.dp).testTag("contact-profile-error"),
            )
        }
        Spacer(Modifier.height(8.dp))
        if (relation != ContactRelation.Self) {
            V4Section(modifier = Modifier.testTag("contact-profile-info-card")) {
                if (friend) {
                    val remark = v4ScanCardRemark(contact.remark)
                    V4ListRow(
                        label = appString(R.string.remark),
                        trailing = V4RowTrailing.Value(remark ?: appString(R.string.not_set), chevron = true),
                        modifier = Modifier.testTag("contact-profile-remark"),
                        onClick = {
                            remarkDraft = contact.remark.orEmpty()
                            remarkEditorVisible = true
                        },
                    )
                }
                Column(Modifier.fillMaxWidth().testTag("contact-profile-actions-card")) {
                    V4ListRow(
                        label = appString(R.string.report),
                        tone = V4RowTone.Danger,
                        divider = friend,
                        leading = { V4Icon(R.drawable.v4_ic_ct_flag, contentDescription = null, size = 20.dp, tint = colors.danger) },
                        modifier = Modifier.testTag("contact-profile-report"),
                        onClick = onOpenReport,
                    )
                    if (friend) {
                        V4ListRow(
                            label = appString(R.string.delete_friend),
                            tone = V4RowTone.Danger,
                            divider = true,
                            enabled = !uiState.isDeletingFriend,
                            leading = { V4Icon(R.drawable.v4_ic_trash, contentDescription = null, size = 20.dp, tint = colors.danger) },
                            modifier = Modifier.testTag("contact-profile-delete"),
                            onClick = { deleteConfirmVisible = true },
                        )
                    }
                }
            }
        }
    }
}
