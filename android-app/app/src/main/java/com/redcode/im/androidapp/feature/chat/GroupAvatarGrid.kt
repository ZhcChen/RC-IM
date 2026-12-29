package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.requiredSize
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Theme

private val GroupAvatarGap = 1.dp

internal data class GroupAvatarTile(
    val member: RoomMember? = null,
    val moreCount: Int = 0,
)

/** 与设计源 `renderGroupAvatar` 一致：当前用户移到末尾，最多展示 4 人。 */
internal fun groupAvatarTiles(
    members: List<RoomMember>,
    currentUserId: String,
    memberCount: Int? = null,
): List<GroupAvatarTile> {
    val normalized =
        if (currentUserId.isBlank()) {
            members
        } else {
            members.filterNot { it.userId == currentUserId } +
                members.filter { it.userId == currentUserId }
        }
    val shown = normalized.take(4).map { GroupAvatarTile(member = it) }
    val total = memberCount ?: members.size
    val remaining = (total - shown.size).coerceAtLeast(0)
    return if (remaining > 0 && shown.size < 4) shown + GroupAvatarTile(moreCount = remaining) else shown
}

/** 2x2 群成员头像网格（v4：外圈裁圆、格子为 v4 渐变头像），取人规则与设计源 `runtime-group-avatar` 一致。 */
@Composable
fun GroupAvatarGrid(
    roomId: String,
    members: List<RoomMember>,
    currentUserId: String,
    memberCount: Int? = null,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    size: Dp = 48.dp,
) {
    val tiles =
        remember(roomId, members, currentUserId, memberCount) {
            groupAvatarTiles(members, currentUserId, memberCount)
        }
    val colors = V4Theme.colors
    Box(
        modifier =
            Modifier
                .size(size)
                .clip(CircleShape)
                .background(colors.separator)
                .testTag("group-avatar-$roomId"),
    ) {
        val tileSize = (size - GroupAvatarGap) / 2
        Column(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(GroupAvatarGap)) {
            tiles.chunked(2).forEach { rowTiles ->
                Row(
                    modifier = Modifier.fillMaxWidth().height(tileSize),
                    horizontalArrangement = Arrangement.spacedBy(GroupAvatarGap),
                ) {
                    rowTiles.forEach { tile ->
                        val member = tile.member
                        if (member != null) {
                            // v4 头像是圆形：放大到覆盖整格再裁成方块，拼成外圈裁圆的 2×2 网格。
                            Box(Modifier.size(tileSize).clipToBounds(), contentAlignment = Alignment.Center) {
                                V4CachedAvatar(
                                    kind = CachedAvatarKind.User,
                                    entityId = member.userId,
                                    objectKey = member.avatarObjectKey,
                                    avatarUrl = member.avatarUrl,
                                    name = member.displayName,
                                    token = accessToken,
                                    avatarCacheRepository = avatarCacheRepository,
                                    size = tileSize * 1.5f,
                                    modifier = Modifier.requiredSize(tileSize * 1.5f),
                                )
                            }
                        } else {
                            Box(
                                modifier =
                                    Modifier
                                        .size(tileSize)
                                        .background(colors.bgSecondary),
                                contentAlignment = Alignment.Center,
                            ) {
                                Text(
                                    text = "+${tile.moreCount}",
                                    color = colors.textSecondary,
                                    fontSize = 9.sp,
                                    lineHeight = 9.sp,
                                    fontWeight = FontWeight.Bold,
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}
