package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.feature.chat.GroupAvatarGrid
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Rule
import org.junit.Test

class GroupAvatarGridUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun groupAvatar_rendersTwoByTwoMemberTiles() {
        composeRule.setContent {
            RedCodeTheme {
                GroupAvatarGrid(
                    roomId = "room-group",
                    members =
                        listOf(
                            RoomMember(userId = "u1", username = "member1"),
                            RoomMember(userId = "u2", username = "member2"),
                            RoomMember(userId = "u3", username = "member3"),
                            RoomMember(userId = "u4", username = "member4"),
                        ),
                    currentUserId = "me",
                    accessToken = "token",
                    avatarCacheRepository = null,
                )
            }
        }

        composeRule.onNodeWithTag("group-avatar-room-group").assertIsDisplayed()
        listOf("u1", "u2", "u3", "u4").forEach { userId ->
            composeRule.onNodeWithTag("cached-avatar-user-$userId").assertIsDisplayed()
        }
    }

    @Test
    fun groupAvatar_rendersMoreTileWhenMemberCountExceedsShownTiles() {
        composeRule.setContent {
            RedCodeTheme {
                GroupAvatarGrid(
                    roomId = "room-group",
                    members =
                        listOf(
                            RoomMember(userId = "u1", username = "member1"),
                            RoomMember(userId = "u2", username = "member2"),
                        ),
                    currentUserId = "me",
                    memberCount = 5,
                    accessToken = "token",
                    avatarCacheRepository = null,
                )
            }
        }

        composeRule.onNodeWithTag("group-avatar-room-group").assertIsDisplayed()
        composeRule.onNodeWithText("+3").assertIsDisplayed()
    }
}
