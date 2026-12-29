package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.contacts.FriendRequestTab
import com.redcode.im.androidapp.feature.contacts.v4.V4FriendRequestsScreen
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import androidx.compose.ui.test.assertTextEquals
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

/**
 * v4 好友申请页（011 T031：v3 `FriendRequestsScreen` 已删除，改测 T028 的 v4 页面）。
 * 数据来自 [InMemoryContactsRepository] 的种子申请（Mia → 我，待处理）。
 */
class FriendRequestsUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    private fun setContent(viewModel: ContactsViewModel, onAddFriend: () -> Unit = {}) {
        composeRule.setContent {
            RedCodeTheme {
                V4FriendRequestsScreen(
                    viewModel = viewModel,
                    accessToken = "token",
                    avatarCacheRepository = null,
                    onBack = {},
                    onAddFriend = onAddFriend,
                    onOpenProfile = {},
                )
            }
        }
    }

    private fun waitForTag(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertExists() }.isSuccess
        }
    }

    @Test
    fun incomingTabShowsPendingRequestWithAcceptAndDeclineActions() {
        val viewModel = ContactsViewModel(InMemoryContactsRepository())
        viewModel.selectRequestTab(FriendRequestTab.Incoming)
        setContent(viewModel)

        composeRule.onNodeWithTag("friend-requests-screen").assertIsDisplayed()
        waitForTag("friend-request-request-mia")
        composeRule.onNodeWithText("Mia").assertIsDisplayed()
        composeRule.onNodeWithText("一起做 Android 联调").assertIsDisplayed()
        composeRule.onNodeWithTag("friend-request-accept-request-mia").assertIsDisplayed()
        composeRule.onNodeWithTag("friend-request-decline-request-mia").assertIsDisplayed()
    }

    @Test
    fun acceptingIncomingRequestHidesRespondActions() {
        val viewModel = ContactsViewModel(InMemoryContactsRepository())
        viewModel.selectRequestTab(FriendRequestTab.Incoming)
        setContent(viewModel)

        waitForTag("friend-request-accept-request-mia")
        composeRule.onNodeWithTag("friend-request-accept-request-mia").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.incomingRequests.none { it.id == "request-mia" && it.status == FriendRequestStatus.Pending }
        }
        composeRule.onNodeWithTag("friend-request-accept-request-mia").assertDoesNotExist()
        composeRule.onNodeWithTag("friend-request-decline-request-mia").assertDoesNotExist()
    }

    @Test
    fun segmentSwitchesToOutgoingEmptyStateAndOpensAddFriend() {
        var addFriendOpened = 0
        val viewModel = ContactsViewModel(InMemoryContactsRepository())
        viewModel.selectRequestTab(FriendRequestTab.Incoming)
        setContent(viewModel, onAddFriend = { addFriendOpened++ })

        composeRule.onNodeWithTag("friend-requests-tabs").assertIsDisplayed()
        composeRule.runOnIdle { viewModel.selectRequestTab(FriendRequestTab.Outgoing) }
        waitForTag("friend-requests-empty")
        composeRule.onNodeWithTag("friend-requests-empty").assertIsDisplayed()
        composeRule.onNodeWithTag("friend-request-request-mia").assertDoesNotExist()
        composeRule.runOnIdle { assertEquals(FriendRequestTab.Outgoing, viewModel.uiState.value.requestTab) }
        composeRule.onNodeWithText("添加好友").performClick()
        composeRule.runOnIdle { assertEquals(1, addFriendOpened) }
    }

    /** 011 T038：带处理时间的申请（今天 / 昨天 / 跨年），收到通过后按服务端返回的处理时间更新。 */
    private class HandledRequestsRepository(seed: List<FriendRequest>) : ContactsRepository {
        override val contacts = MutableStateFlow<List<Contact>>(emptyList())
        override val incomingRequests = MutableStateFlow(seed.filter { it.isIncoming })
        override val outgoingRequests = MutableStateFlow(seed.filterNot { it.isIncoming })

        override suspend fun search(query: String): List<Contact> = emptyList()

        override suspend fun addLocalContact(contact: Contact) = Unit

        override suspend fun respondFriendRequest(requestId: String, accept: Boolean) {
            val status = if (accept) FriendRequestStatus.Accepted else FriendRequestStatus.Declined
            incomingRequests.value =
                incomingRequests.value.map { if (it.id == requestId) it.copy(status = status, respondedAt = Instant.now().toString()) else it }
        }
    }

    private fun req(id: String, status: FriendRequestStatus, respondedAt: Instant?, incoming: Boolean = true, createdAt: Instant? = null) =
        FriendRequest(
            id = id,
            status = status,
            counterpartyUserId = "user-$id",
            counterpartyDisplayName = "Peer $id",
            isIncoming = incoming,
            createdAt = createdAt?.toString() ?: "2024-01-01T00:00:00Z",
            respondedAt = respondedAt?.toString(),
        )

    @Test
    fun handledRequestsAreGroupedByRespondedDayWithAcceptedCountAndTime() {
        val zone = ZoneId.systemDefault()
        val today = LocalDate.now(zone)
        // 取当天 / 昨天的 12:00，避免跑测时刚好跨午夜。
        val todayNoon = today.atTime(12, 0).atZone(zone).toInstant()
        val yesterdayNoon = today.minusDays(1).atTime(12, 0).atZone(zone).toInstant()
        val crossYear = LocalDate.of(today.year - 1, 3, 4).atTime(9, 30).atZone(zone).toInstant()
        val repository =
            HandledRequestsRepository(
                listOf(
                    // 昨天 11:00 收到、未处理：待处理行与已处理行同一格式“昨天 HH:mm”（审查第 4 条）。
                    req("pending", FriendRequestStatus.Pending, null, createdAt = yesterdayNoon.minusSeconds(3_600)),
                    req("t1", FriendRequestStatus.Accepted, todayNoon),
                    req("t2", FriendRequestStatus.Declined, todayNoon.minusSeconds(60)),
                    req("y1", FriendRequestStatus.Accepted, yesterdayNoon),
                    req("y2", FriendRequestStatus.Accepted, yesterdayNoon.minusSeconds(60)),
                    req("old", FriendRequestStatus.Declined, crossYear),
                ),
            )
        val viewModel = ContactsViewModel(repository)
        viewModel.selectRequestTab(FriendRequestTab.Incoming)
        setContent(viewModel)

        val todayKey = today.toString()
        val yesterdayKey = today.minusDays(1).toString()
        val oldKey = LocalDate.of(today.year - 1, 3, 4).toString()
        waitForTag("friend-requests-day-$todayKey")
        // 待处理保持原分区，处理时间不显示在待处理行。
        composeRule.onNodeWithTag("friend-request-accept-pending").assertExists()
        composeRule.onNodeWithTag("friend-requests-day-label-$todayKey", useUnmergedTree = true).assertTextEquals("今天")
        composeRule.onNodeWithTag("friend-requests-day-count-$todayKey", useUnmergedTree = true).assertTextEquals("当日通过 1 人")
        composeRule.onNodeWithTag("friend-requests-day-label-$yesterdayKey", useUnmergedTree = true).assertTextEquals("昨天")
        composeRule.onNodeWithTag("friend-requests-day-count-$yesterdayKey", useUnmergedTree = true).assertTextEquals("当日通过 2 人")
        // 当日通过 0 人：只显示日期。
        composeRule.onNodeWithTag("friend-requests-day-label-$oldKey", useUnmergedTree = true).assertTextEquals("${today.year - 1}年3月4日")
        composeRule.onNodeWithTag("friend-requests-day-count-$oldKey", useUnmergedTree = true).assertDoesNotExist()
        val clock = DateTimeFormatter.ofPattern("HH:mm")
        composeRule.onNodeWithTag("friend-request-time-t1", useUnmergedTree = true).assertTextEquals("  今天 ${todayNoon.atZone(zone).format(clock)}")
        composeRule.onNodeWithTag("friend-request-time-y1", useUnmergedTree = true).assertTextEquals("  昨天 ${yesterdayNoon.atZone(zone).format(clock)}")
        composeRule.onNodeWithTag("friend-request-time-old", useUnmergedTree = true).assertTextEquals("  ${today.year - 1}-03-04")
        composeRule
            .onNodeWithTag("friend-request-time-pending", useUnmergedTree = true)
            .assertTextEquals("  昨天 ${yesterdayNoon.minusSeconds(3_600).atZone(zone).format(clock)}")

        // 真实点击“通过”：申请移入今天分组，当日通过人数 +1。
        composeRule.onNodeWithTag("friend-request-accept-pending").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("friend-requests-day-count-$todayKey", useUnmergedTree = true).assertTextEquals("当日通过 2 人") }.isSuccess
        }
        composeRule.onNodeWithTag("friend-request-accept-pending").assertDoesNotExist()
        composeRule.onNodeWithTag("friend-request-time-pending", useUnmergedTree = true).assertExists()
    }
}
