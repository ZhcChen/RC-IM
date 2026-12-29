package com.redcode.im.androidapp.feature.share

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome
import kotlinx.coroutines.flow.Flow

/** 选择会话时的过滤：标题包含关键字（忽略大小写），只列出能发消息的会话（对方已删除的私聊除外）。 */
object ShareTargetFilter {
    fun filter(
        chats: List<ChatSummary>,
        query: String,
    ): List<ChatSummary> {
        val keyword = query.trim()
        return chats
            .filterNot { it.peerDeleted }
            .filter { keyword.isEmpty() || it.title.contains(keyword, ignoreCase = true) }
    }
}

/**
 * 011 T050 接收“分享到 Chatly”：全屏选择会话 → 发送前确认（目标会话 + 内容摘要）→ 打开该会话并按会话内同一通道发送。
 * 叠在主界面之上（登录后才显示），返回键 / 取消放弃本次分享。
 */
@Composable
fun V4ShareTargetScreen(
    payload: SharePayload,
    chats: Flow<List<ChatSummary>>,
    onCancel: () -> Unit,
    onConfirm: (ChatSummary) -> Unit,
) {
    val colors = V4Theme.colors
    val all by chats.collectAsStateWithLifecycle(initialValue = emptyList())
    var query by rememberSaveable { mutableStateOf("") }
    var target by remember { mutableStateOf<ChatSummary?>(null) }
    val visible = remember(all, query) { ShareTargetFilter.filter(all, query) }
    BackHandler(enabled = target == null, onBack = onCancel)
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.bg).testTag("share-target-screen")) {
            Column(
                Modifier
                    .fillMaxSize()
                    .windowInsetsPadding(WindowInsets.systemBars.union(WindowInsets.displayCutout).only(androidx.compose.foundation.layout.WindowInsetsSides.Top + androidx.compose.foundation.layout.WindowInsetsSides.Horizontal))
                    .imePadding(),
            ) {
                V4TopBar(
                    title = appString(R.string.v4_t050_share_title),
                    style = V4TopBarStyle.Plain,
                    navigation = {
                        V4RoundButton(
                            onClick = onCancel,
                            text = appString(R.string.cancel),
                            modifier = Modifier.testTag("share-cancel"),
                        )
                    },
                )
                V4SearchField(
                    value = query,
                    onValueChange = { query = it },
                    placeholder = appString(R.string.v4_t050_share_search),
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 6.dp).testTag("share-search"),
                )
                Text(
                    text = shareSummary(payload),
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 6.dp),
                )
                if (visible.isEmpty()) {
                    Text(
                        text = appString(R.string.v4_t050_share_empty),
                        style = V4Theme.typography.md,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                        modifier = Modifier.fillMaxWidth().padding(32.dp),
                    )
                }
                LazyColumn(
                    modifier = Modifier.weight(1f).fillMaxWidth().testTag("share-target-list"),
                    contentPadding = PaddingValues(bottom = 24.dp),
                ) {
                    items(visible, key = { it.roomId }) { chat ->
                        V4ListRow(
                            label = chat.title,
                            leading = { V4Avatar(name = chat.title, size = 40.dp) },
                            divider = true,
                            modifier = Modifier.testTag("share-target-${chat.roomId}"),
                            onClick = { target = chat },
                        )
                    }
                }
                Box(Modifier.navigationBarsPadding())
            }
            target?.let { chat ->
                V4OverlayHost(onDismissed = { target = null }) { shown, dismiss ->
                    V4Alert(
                        visible = shown,
                        title = appString(R.string.v4_t050_share_confirm_title, chat.title),
                        text = shareSummary(payload),
                        confirmLabel = appString(R.string.v4_t050_share_send),
                        cancelLabel = appString(R.string.cancel),
                        confirmTestTag = "share-confirm",
                        onConfirm = { onConfirm(chat) },
                        onDismiss = dismiss,
                    )
                }
            }
        }
    }
}

/** 内容摘要：文字取前 80 字，附件显示个数。 */
@Composable
private fun shareSummary(payload: SharePayload): String {
    val parts = mutableListOf<String>()
    payload.text?.let { text -> parts += if (text.length > 80) text.take(80) + "…" else text }
    if (payload.uris.isNotEmpty()) parts += appString(R.string.v4_t050_share_attachments, payload.uris.size)
    return parts.joinToString("\n")
}
