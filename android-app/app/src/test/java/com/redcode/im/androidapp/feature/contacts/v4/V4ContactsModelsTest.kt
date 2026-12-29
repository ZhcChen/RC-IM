package com.redcode.im.androidapp.feature.contacts.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.ContactRelation
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.data.blocked.BlockedRepository
import com.redcode.im.androidapp.data.contacts.BackendUser
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.presence.LastSeenBucket
import com.redcode.im.androidapp.data.presence.UserPresence
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.contacts.NameLatinizer
import com.redcode.im.androidapp.feature.settings.BlockedUsersViewModel
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.components.PresenceSubtitle
import com.redcode.im.androidapp.ui.components.presenceSubtitle
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import java.time.Instant
import java.time.ZoneOffset
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class V4ContactsModelsTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private fun contact(id: String, name: String, remark: String? = null, nickname: String? = name, account: String = id, phone: String? = null, bio: String? = null) =
        Contact(userId = id, accountName = account, displayName = remark ?: name, remark = remark, nickname = nickname, phone = phone, signature = bio)

    // region 名字与目录

    @Test
    fun mainNamePrefersRemarkAndKeepsOriginalNickname() {
        val c = contact("u1", "miguel", remark = "老客户")
        assertEquals("老客户", c.v4MainName)
        assertEquals("miguel", c.v4OriginalName)
        assertEquals("miguel", c.v4TitleName(isFriend = false))
        assertEquals("老客户", c.v4TitleName(isFriend = true))
        // 无备注时没有原昵称；备注与昵称相同也不重复显示。
        assertNull(contact("u2", "Ana").v4OriginalName)
        assertNull(contact("u3", "Ana", remark = "Ana").v4OriginalName)
        // 缓存联系人没有昵称：displayName 已是备注时不显示原名。
        assertNull(Contact("u4", "acc", "VIP", remark = "VIP").v4OriginalName)
    }

    @Test
    fun directoryGroupsByLetterSortsWithinGroupAndPutsHashLast() {
        val contacts =
            listOf(
                contact("b", "beto"),
                contact("a2", "Álvaro"),
                contact("a1", "Ana López"),
                contact("n", "123 Tienda"),
                contact("m", "miguel", remark = "Lalo"),
                contact("z", "Zoé"),
            )
        val dir = v4ContactDirectory(contacts, "", NameLatinizer.Identity)
        assertFalse(dir.isSearching)
        assertEquals(listOf("A", "B", "L", "Z", "#"), dir.sections.map { it.letter })
        assertEquals(listOf("a2", "a1"), dir.sections[0].contacts.map { it.userId })
        assertEquals(6, dir.total)
        val index = dir.index
        assertEquals(27, index.size)
        assertEquals(setOf("A", "B", "L", "Z", "#"), index.filter { it.enabled }.map { it.letter }.toSet())
    }

    @Test
    fun directoryUsesLatinizerForChineseNames() {
        val latinizer = NameLatinizer { if (it == "王小明") "wang xiao ming" else it }
        val dir = v4ContactDirectory(listOf(contact("w", "王小明"), contact("a", "Ana")), "", latinizer)
        assertEquals(listOf("A", "W"), dir.sections.map { it.letter })
    }

    @Test
    fun searchMatchesRemarkNicknameAccountIgnoringAccentsCaseAndAt() {
        val contacts = listOf(contact("1", "Sofía Hernández", account = "525566770011"), contact("2", "miguel", remark = "老客户"), contact("3", "Ana"))
        assertEquals(listOf("1"), v4ContactDirectory(contacts, "sofia").searchResults!!.map { it.userId })
        assertEquals(listOf("1"), v4ContactDirectory(contacts, "@5255667").searchResults!!.map { it.userId })
        assertEquals(listOf("2"), v4ContactDirectory(contacts, "客户").searchResults!!.map { it.userId })
        assertEquals(listOf("2"), v4ContactDirectory(contacts, "MIGUEL").searchResults!!.map { it.userId })
        assertTrue(v4ContactDirectory(contacts, "nadie").searchResults!!.isEmpty())
        assertEquals(3, v4ContactDirectory(contacts, "  ").sections.sumOf { it.contacts.size })
    }

    @Test
    fun pendingIncomingCountOnlyCountsIncomingPending() {
        val requests =
            listOf(
                request("1", incoming = true),
                request("2", incoming = true, status = FriendRequestStatus.Accepted),
                request("3", incoming = false),
            )
        assertEquals(1, v4PendingIncomingCount(requests))
    }

    // endregion

    // region 好友申请

    private fun request(id: String, incoming: Boolean, status: FriendRequestStatus = FriendRequestStatus.Pending, createdAt: String? = null) =
        FriendRequest(id = id, status = status, counterpartyUserId = "peer-$id", counterpartyDisplayName = "Peer $id", isIncoming = incoming, createdAt = createdAt)

    @Test
    fun requestRowsTailsAndOrdering() {
        val all =
            listOf(
                request("old", true, FriendRequestStatus.Accepted, "2026-11-01T10:00:00Z"),
                request("p1", true, createdAt = "2026-11-18T10:00:00Z"),
                request("p2", true, createdAt = "2026-11-19T10:00:00Z"),
                request("dec", true, FriendRequestStatus.Declined, "2026-11-19T11:00:00Z"),
                request("out", false),
            )
        val rows = v4RequestRows(all, incoming = true, withdrawEnabled = true)
        assertEquals(listOf("p2", "p1", "dec", "old"), rows.map { it.request.id })
        assertEquals(listOf(V4RequestTail.RespondButtons, V4RequestTail.RespondButtons, V4RequestTail.Declined, V4RequestTail.Accepted), rows.map { it.tail })
        assertTrue(rows.none { it.canWithdraw })
        val outgoing =
            listOf(request("o1", false), request("o2", false, FriendRequestStatus.Withdrawn), request("o3", false, FriendRequestStatus.Accepted))
        val outRows = v4RequestRows(outgoing, incoming = false, withdrawEnabled = true)
        assertEquals(listOf(V4RequestTail.Waiting, V4RequestTail.Withdrawn, V4RequestTail.Accepted), outRows.map { it.tail })
        assertEquals(listOf(true, false, false), outRows.map { it.canWithdraw })
        // 后台关闭撤回：不显示撤回。
        assertTrue(v4RequestRows(outgoing, incoming = false, withdrawEnabled = false).none { it.canWithdraw })
    }

    @Test
    fun pendingRowTimeUsesSameFormatAsHandled() {
        // 011 T038 审查第 4 条：待处理行按收到时间显示，格式与已处理行一致（今天 / 昨天 HH:mm、MM-dd HH:mm、跨年 yyyy-MM-dd）。
        val now = Instant.parse("2026-11-20T12:00:00Z")
        val utc = ZoneOffset.UTC
        fun pending(createdAt: String?) = request("p", true, createdAt = createdAt)
        assertEquals(V4HandledTime.Today("09:30"), v4RequestRowTime(pending("2026-11-20T09:30:00Z"), now, utc))
        assertEquals(V4HandledTime.Yesterday("23:00"), v4RequestRowTime(pending("2026-11-19T23:00:00Z"), now, utc))
        assertEquals(V4HandledTime.Text("11-02 08:00"), v4RequestRowTime(pending("2026-11-02T08:00:00+00:00"), now, utc))
        assertEquals(V4HandledTime.Text("2025-12-31"), v4RequestRowTime(pending("2025-12-31T08:00:00Z"), now, utc))
        assertNull(v4RequestRowTime(pending("bad"), now, utc))
        assertNull(v4RequestRowTime(pending(null), now, utc))
        // 待处理即使带了 responded_at 也按收到时间；已处理走处理时间。
        val pendingWithResponded =
            FriendRequest(
                id = "pr",
                status = FriendRequestStatus.Pending,
                counterpartyUserId = "u",
                counterpartyDisplayName = "U",
                isIncoming = true,
                createdAt = "2026-11-19T08:00:00Z",
                respondedAt = "2026-11-20T08:00:00Z",
            )
        assertEquals(V4HandledTime.Yesterday("08:00"), v4RequestRowTime(pendingWithResponded, now, utc))
        val accepted = pendingWithResponded.copy(status = FriendRequestStatus.Accepted)
        assertEquals(V4HandledTime.Today("08:00"), v4RequestRowTime(accepted, now, utc))
    }

    // 011 T038：处理时间、按处理日期分组与当日通过人数（四端通用，不读权益）。

    private fun handled(
        id: String,
        incoming: Boolean = true,
        status: FriendRequestStatus = FriendRequestStatus.Accepted,
        respondedAt: String? = null,
        createdAt: String? = "2026-01-01T00:00:00Z",
    ) = FriendRequest(
        id = id,
        status = status,
        counterpartyUserId = "peer-$id",
        counterpartyDisplayName = "Peer $id",
        isIncoming = incoming,
        createdAt = createdAt,
        respondedAt = respondedAt,
    )

    @Test
    fun handledTimeTodayYesterdayThisYearAndOtherYear() {
        val now = Instant.parse("2026-12-02T12:00:00Z")
        val utc = ZoneOffset.UTC
        assertEquals(V4HandledTime.Today("09:05"), v4HandledTime(handled("a", respondedAt = "2026-12-02T09:05:00Z"), now, utc))
        assertEquals(V4HandledTime.Yesterday("23:59"), v4HandledTime(handled("b", respondedAt = "2026-12-01T23:59:00Z"), now, utc))
        assertEquals(V4HandledTime.Text("11-30 08:07"), v4HandledTime(handled("c", respondedAt = "2026-11-30T08:07:00+00:00"), now, utc))
        assertEquals(V4HandledTime.Text("01-01 00:00"), v4HandledTime(handled("d", respondedAt = "2026-01-01T00:00:00Z"), now, utc))
        assertEquals(V4HandledTime.Text("2025-12-31"), v4HandledTime(handled("e", respondedAt = "2025-12-31T23:59:00Z"), now, utc))
        // 时钟偏差的“未来”时间按今天。
        assertEquals(V4HandledTime.Today("13:00"), v4HandledTime(handled("f", respondedAt = "2026-12-02T13:00:00Z"), now, utc))
        // 用处理时间而不是收到时间；缺处理时间退回收到时间；都没有则不显示。
        assertEquals(
            V4HandledTime.Yesterday("10:00"),
            v4HandledTime(handled("g", respondedAt = null, createdAt = "2026-12-01T10:00:00Z"), now, utc),
        )
        assertNull(v4HandledTime(handled("h", respondedAt = "bad", createdAt = null), now, utc))
        // 待处理申请不显示处理时间。
        assertNull(v4HandledTime(handled("p", status = FriendRequestStatus.Pending, respondedAt = "2026-12-02T09:00:00Z"), now, utc))
    }

    @Test
    fun handledTimeUsesLocalZoneAtDayBoundaries() {
        // UTC 2026-12-01 16:30 = 上海 12-02 00:30（今天）；= 墨西哥城 12-01 10:30（昨天）。
        val now = Instant.parse("2026-12-02T04:00:00Z") // 上海 12:00、墨西哥城 12-01 22:00
        val request = handled("z", respondedAt = "2026-12-01T16:30:00Z")
        assertEquals(V4HandledTime.Today("00:30"), v4HandledTime(request, now, java.time.ZoneId.of("Asia/Shanghai")))
        assertEquals(V4HandledTime.Today("10:30"), v4HandledTime(request, now, java.time.ZoneId.of("America/Mexico_City")))
        val later = Instant.parse("2026-12-02T12:00:00Z") // 墨西哥城 12-02 06:00
        assertEquals(V4HandledTime.Yesterday("10:30"), v4HandledTime(request, later, java.time.ZoneId.of("America/Mexico_City")))
        // 跨年边界：UTC 2025-12-31 20:00 在上海是 2026-01-01 04:00，属本年。
        val newYear = handled("ny", respondedAt = "2025-12-31T20:00:00Z")
        val inJune = Instant.parse("2026-06-01T00:00:00Z")
        assertEquals(V4HandledTime.Text("01-01 04:00"), v4HandledTime(newYear, inJune, java.time.ZoneId.of("Asia/Shanghai")))
        assertEquals(V4HandledTime.Text("2025-12-31"), v4HandledTime(newYear, inJune, ZoneOffset.UTC))
    }

    @Test
    fun dayLabelBuckets() {
        val today = java.time.LocalDate.of(2026, 12, 2)
        assertEquals(V4RequestDayLabel.Today, v4RequestDayLabel(today, today))
        assertEquals(V4RequestDayLabel.Yesterday, v4RequestDayLabel(today.minusDays(1), today))
        assertEquals(V4RequestDayLabel.ThisYear(1, 5), v4RequestDayLabel(java.time.LocalDate.of(2026, 1, 5), today))
        assertEquals(V4RequestDayLabel.WithYear(2025, 12, 31), v4RequestDayLabel(java.time.LocalDate.of(2025, 12, 31), today))
        // 1 月 1 日的“昨天”是去年 12 月 31 日。
        assertEquals(V4RequestDayLabel.Yesterday, v4RequestDayLabel(java.time.LocalDate.of(2025, 12, 31), java.time.LocalDate.of(2026, 1, 1)))
    }

    @Test
    fun sectionsKeepPendingAndGroupHandledByRespondedDayWithAcceptedIncomingCount() {
        val shanghai = java.time.ZoneId.of("Asia/Shanghai")
        val requests =
            listOf(
                handled("p1", status = FriendRequestStatus.Pending, createdAt = "2026-12-02T01:00:00Z"),
                // 12-02（上海）：两个收到且通过 + 一个收到但拒绝。
                handled("a1", respondedAt = "2026-12-02T02:00:00Z"),
                handled("a2", respondedAt = "2026-12-01T16:30:00Z"), // 上海 12-02 00:30
                handled("d1", status = FriendRequestStatus.Declined, respondedAt = "2026-12-02T03:00:00Z"),
                // 12-01（上海）：收到且通过一个（UTC 15:59 = 上海 23:59）。
                handled("a3", respondedAt = "2026-12-01T15:59:00Z"),
                // 收到时间在 12-02，但处理在 11-20：按处理日期归组。
                handled("a4", respondedAt = "2026-11-20T04:00:00Z", createdAt = "2026-12-02T00:00:00Z"),
                // 已通过但缺处理时间：按收到时间归组，但不计入人数。
                handled("a5", respondedAt = null, createdAt = "2026-11-20T05:00:00Z"),
                // 时间全缺：放最后、无日期。
                handled("x", status = FriendRequestStatus.Declined, respondedAt = null, createdAt = null),
            )
        val rows = v4RequestRows(requests, incoming = true, withdrawEnabled = false)
        val sections = v4RequestSections(rows, shanghai)
        assertEquals(listOf("p1"), sections.pending.map { it.request.id })
        fun d(y: Int, m: Int, day: Int) = java.time.LocalDate.of(y, m, day)
        assertEquals(listOf(d(2026, 12, 2), d(2026, 12, 1), d(2026, 11, 20), null), sections.days.map { it.day })
        assertEquals(listOf(listOf("d1", "a1", "a2"), listOf("a3"), listOf("a5", "a4"), listOf("x")), sections.days.map { g -> g.rows.map { it.request.id } })
        assertEquals(listOf(2, 1, 1, 0), sections.days.map { it.acceptedIncoming })
        // 同一批数据换成 UTC：a2 回到 12-01，a3 也在 12-01。
        val utc = v4RequestSections(rows, ZoneOffset.UTC)
        assertEquals(listOf(1, 2), utc.days.take(2).map { it.acceptedIncoming })
    }

    @Test
    fun sameRespondedTimeKeepsIncomingOrder() {
        // 011 T038 审查第 6 条：处理时间相同（服务端同一事务的 NOW()）时保持传入顺序（收到时间倒序），不按 id 决胜。
        val at = "2026-12-02T02:00:00Z"
        val requests =
            listOf(
                handled("b-newer", respondedAt = at, createdAt = "2026-11-30T00:00:00Z"),
                handled("a-older", respondedAt = at, createdAt = "2026-11-29T00:00:00Z"),
                handled("c-oldest", respondedAt = at, createdAt = "2026-11-28T00:00:00Z"),
            )
        val rows = v4RequestRows(requests, incoming = true, withdrawEnabled = false)
        val sections = v4RequestSections(rows, ZoneOffset.UTC)
        assertEquals(listOf("b-newer", "a-older", "c-oldest"), sections.days.single().rows.map { it.request.id })
    }

    @Test
    fun acceptedCountOnlyIncomingAccepted() {
        val day = "2026-12-02T02:00:00Z"
        assertTrue(handled("in", respondedAt = day).v4CountsAsAcceptedIncoming())
        // 我发出、对方通过：不计。
        assertFalse(handled("out", incoming = false, respondedAt = day).v4CountsAsAcceptedIncoming())
        assertFalse(handled("dec", status = FriendRequestStatus.Declined, respondedAt = day).v4CountsAsAcceptedIncoming())
        assertFalse(handled("wd", status = FriendRequestStatus.Withdrawn, respondedAt = day).v4CountsAsAcceptedIncoming())
        assertFalse(handled("none", respondedAt = null).v4CountsAsAcceptedIncoming())
        val outgoing = listOf(handled("o1", incoming = false, respondedAt = day), handled("o2", incoming = false, respondedAt = day))
        val sections = v4RequestSections(v4RequestRows(outgoing, incoming = false, withdrawEnabled = false), ZoneOffset.UTC)
        assertEquals(listOf(0), sections.days.map { it.acceptedIncoming })
    }

    @Test
    fun friendRequestDtoParsesRespondedAt() {
        val json =
            """{"id":"r1","requester":{"id":"u1","username":"mia"},"addressee":{"id":"me","username":"me"},""" +
                """"status":"accepted","is_incoming":true,"created_at":"2026-12-01T10:00:00Z","responded_at":"2026-12-02T02:00:00Z"}"""
        val request = Json { ignoreUnknownKeys = true }.decodeFromString(com.redcode.im.androidapp.data.contacts.BackendFriendRequest.serializer(), json).toDomain()
        assertEquals("2026-12-02T02:00:00Z", request.respondedAt)
        assertTrue(request.v4CountsAsAcceptedIncoming())
    }

    // endregion

    // region 添加好友

    private val mx = AccountPhoneRule(countryCode = "52", localLength = 10)

    @Test
    fun addFriendModesFollowPhoneRule() {
        assertEquals(listOf(V4AddFriendMode.Phone, V4AddFriendMode.Username), v4AddFriendModes(mx))
        assertEquals(listOf(V4AddFriendMode.Username), v4AddFriendModes(null))
    }

    @Test
    fun addFriendInputValidationAndKeyword() {
        assertEquals(V4AddFriendInput.PhoneEmpty, v4AddFriendInput(V4AddFriendMode.Phone, " ", mx, "me"))
        assertEquals(V4AddFriendInput.PhoneLength(10, 4), v4AddFriendInput(V4AddFriendMode.Phone, "55 12", mx, "me"))
        assertEquals(V4AddFriendInput.Keyword("525598761234"), v4AddFriendInput(V4AddFriendMode.Phone, "55 9876 1234", mx, "me"))
        // 粘贴完整号码时去掉重复区号。
        assertEquals(V4AddFriendInput.Keyword("525598761234"), v4AddFriendInput(V4AddFriendMode.Phone, "+52 55 9876 1234", mx, "me"))
        assertEquals(V4AddFriendInput.UsernameEmpty, v4AddFriendInput(V4AddFriendMode.Username, "@ ", mx, "me"))
        assertEquals(V4AddFriendInput.Keyword("ana_mx"), v4AddFriendInput(V4AddFriendMode.Username, " @ana_mx ", mx, "me"))
        assertEquals(V4AddFriendInput.Self, v4AddFriendInput(V4AddFriendMode.Username, "@ME", mx, "me"))
        assertEquals(V4AddFriendInput.Self, v4AddFriendInput(V4AddFriendMode.Phone, "5512340000", mx, "525512340000"))
        // 没有手机号规则时手机号模式退回用户名搜索。
        assertEquals(V4AddFriendInput.Keyword("5512"), v4AddFriendInput(V4AddFriendMode.Phone, "5512", null, "me"))
    }

    @Test
    fun addFriendCardAction() {
        assertEquals(V4AddFriendAction.Self, v4AddFriendAction(ContactRelation.Self, justSent = false))
        assertEquals(V4AddFriendAction.Message, v4AddFriendAction(ContactRelation.Friend, justSent = true))
        assertEquals(V4AddFriendAction.Sent, v4AddFriendAction(ContactRelation.None, justSent = true))
        assertEquals(V4AddFriendAction.Pending, v4AddFriendAction(ContactRelation.OutgoingPending, justSent = false))
        assertEquals(V4AddFriendAction.Accept, v4AddFriendAction(ContactRelation.IncomingPending, justSent = false))
        assertEquals(V4AddFriendAction.Add, v4AddFriendAction(ContactRelation.None, justSent = false))
    }

    @Test
    fun privacyDeniedFriendRequestIsRecognisedByCodeAndLocalized() {
        val denied = NetworkFailure(statusCode = 403, message = "La configuración de privacidad de este usuario no permite agregarlo como amigo", code = 40303)
        assertTrue(denied.isFriendRequestNotAllowed())
        assertTrue(RuntimeException("wrap", denied).isFriendRequestNotAllowed())
        assertEquals("对方的隐私设置不允许添加好友", localizeServerError(denied))
        // 其它 403（如被拉黑、40305 资料受限）不算。
        assertFalse(NetworkFailure(statusCode = 403, message = "x", code = 40305).isFriendRequestNotAllowed())
        assertFalse(NetworkFailure(statusCode = 400, message = "x", code = 40303).isFriendRequestNotAllowed())
        // 业务码缺失（旧调用）但文案是服务端原文时也能本地化。
        assertEquals("对方的隐私设置不允许添加好友", localizeServerError(NetworkFailure(statusCode = 403, message = "对方的隐私设置不允许添加好友")))
    }

    @Test
    fun addContactReportsPrivacyDeniedToCaller() = runTest {
        val repository =
            object : ContactsRepository by InMemoryContactsRepository() {
                override suspend fun sendFriendRequest(targetUserId: String, message: String?) {
                    throw NetworkFailure(statusCode = 403, message = "denied", code = FRIEND_REQUEST_NOT_ALLOWED_CODE)
                }
            }
        val viewModel = ContactsViewModel(repository)
        var result: Pair<Boolean, String?>? = null
        viewModel.addContact(contact("t", "Target")) { ok, message -> result = ok to message }
        advanceUntilIdle()
        assertEquals(false to "对方的隐私设置不允许添加好友", result)
        viewModel.clearError()
        assertNull(viewModel.uiState.value.errorMessage)
    }

    // endregion

    // region 资料页与隐私显示矩阵

    @Test
    fun profilePrimaryAction() {
        assertEquals(V4ProfilePrimary.None, v4ProfilePrimary(ContactRelation.Self, blocked = false, requestSent = false))
        assertEquals(V4ProfilePrimary.FriendActions, v4ProfilePrimary(ContactRelation.Friend, blocked = true, requestSent = false))
        assertEquals(V4ProfilePrimary.Unblock, v4ProfilePrimary(ContactRelation.None, blocked = true, requestSent = false))
        assertEquals(V4ProfilePrimary.Pending, v4ProfilePrimary(ContactRelation.None, blocked = false, requestSent = true))
        assertEquals(V4ProfilePrimary.Pending, v4ProfilePrimary(ContactRelation.OutgoingPending, blocked = false, requestSent = false))
        assertEquals(V4ProfilePrimary.Accept, v4ProfilePrimary(ContactRelation.IncomingPending, blocked = false, requestSent = false))
        assertEquals(V4ProfilePrimary.Add, v4ProfilePrimary(ContactRelation.None, blocked = false, requestSent = false))
    }

    @Test
    fun profileMenuItems() {
        assertEquals(
            listOf(V4ProfileMenuItem.EditRemark, V4ProfileMenuItem.Block, V4ProfileMenuItem.DeleteFriend, V4ProfileMenuItem.Report),
            v4ProfileMenu(ContactRelation.Friend, blocked = false),
        )
        assertEquals(listOf(V4ProfileMenuItem.Unblock, V4ProfileMenuItem.Report), v4ProfileMenu(ContactRelation.None, blocked = true))
        assertTrue(v4ProfileMenu(ContactRelation.Self, blocked = false).isEmpty())
    }

    /**
     * 服务端规则（`user_settings::visible_to`）：0 所有人、1 仅联系人（好友）、2 没有人。这里按规则生成服务端会返回的
     * 用户对象 / presence，再校验客户端显示——客户端不自己判断可见性，只按字段有无显示。
     */
    private fun serverVisible(level: Int, isFriend: Boolean) = when (level) {
        0 -> true
        1 -> isFriend
        else -> false
    }

    private val json = Json { ignoreUnknownKeys = true }

    @Test
    fun phoneVisibilityMatrixFollowsServerFields() {
        for (level in 0..2) {
            for (isFriend in listOf(true, false)) {
                val visible = serverVisible(level, isFriend)
                val body = """{"id":"u","username":"525598761234","nickname":"Pedro"${if (visible) ",\"phone\":\"525598761234\"" else ""}}"""
                val user = json.decodeFromString(BackendUser.serializer(), body).toContact()
                val rows = v4ProfileInfoRows(user, isFriend)
                val phoneShown = rows.any { it is V4ProfileInfoRow.Phone }
                assertEquals("phone level=$level friend=$isFriend", visible, phoneShown)
                assertEquals(isFriend, rows.first() is V4ProfileInfoRow.Remark)
                assertTrue(rows.any { it is V4ProfileInfoRow.Username })
            }
        }
    }

    @Test
    fun lastSeenVisibilityMatrixFollowsServerFields() {
        val now = Instant.parse("2026-11-20T12:00:00Z")
        val seen = Instant.parse("2026-11-20T11:55:00Z")
        for (level in 0..2) {
            for (isFriend in listOf(true, false)) {
                for (online in listOf(true, false)) {
                    val visible = serverVisible(level, isFriend)
                    // 服务端：可见时给 online + last_seen_at；不可见时 online=false、last_seen_at=null、给档位。
                    val presence =
                        if (visible) UserPresence("u", online, seen) else UserPresence("u", false, null, LastSeenBucket.Recently)
                    val subtitle = presenceSubtitle(presence, now, ZoneOffset.UTC)
                    val expected =
                        when {
                            !visible -> PresenceSubtitle.Bucket(LastSeenBucket.Recently)
                            online -> PresenceSubtitle.Online
                            else -> PresenceSubtitle.MinutesAgo(5)
                        }
                    assertEquals("level=$level friend=$isFriend online=$online", expected, subtitle)
                }
            }
        }
    }

    @Test
    fun presenceDegradesWhenFieldsAreMissing() {
        val now = Instant.parse("2026-11-20T12:00:00Z")
        // 服务端没返回该用户：不显示。
        assertNull(presenceSubtitle(null, now))
        // 旧服务端（无档位字段）离线且无时间：沿用 v3 “很久以前在线”。
        assertEquals(PresenceSubtitle.LongAgo, presenceSubtitle(UserPresence("u", false, null), now))
        // 档位四种取值；未知取值当作缺字段。
        assertEquals(LastSeenBucket.WithinWeek, LastSeenBucket.fromWire("within_week"))
        assertEquals(LastSeenBucket.WithinMonth, LastSeenBucket.fromWire(" within_month "))
        assertEquals(LastSeenBucket.LongAgo, LastSeenBucket.fromWire("long_ago"))
        assertNull(LastSeenBucket.fromWire("someday"))
        assertNull(LastSeenBucket.fromWire(null))
        assertEquals(PresenceSubtitle.Bucket(LastSeenBucket.LongAgo).resId, PresenceSubtitle.LongAgo.resId)
    }

    @Test
    fun profileInfoRowsOmitBlankFields() {
        val rows = v4ProfileInfoRows(Contact("u", "", "Ana", remark = " ", signature = " ", phone = ""), isFriend = true)
        assertEquals(listOf(V4ProfileInfoRow.Remark(null)), rows)
        val full = v4ProfileInfoRows(contact("u", "Ana", remark = "VIP", account = "ana", phone = "+52 55", bio = "CDMX"), isFriend = true)
        assertEquals(
            listOf(V4ProfileInfoRow.Remark("VIP"), V4ProfileInfoRow.Username("ana"), V4ProfileInfoRow.Phone("+52 55"), V4ProfileInfoRow.Bio("CDMX")),
            full,
        )
    }

    @Test
    fun backendUserMapsNicknameAndPhoneAndOldServerOmitsThem() {
        val old = json.decodeFromString(BackendUser.serializer(), """{"id":"u","username":"acc","nickname":" Ana "}""").toContact(remark = "VIP")
        assertEquals("Ana", old.nickname)
        assertNull(old.phone)
        assertEquals("VIP", old.displayName)
        assertEquals("Ana", old.v4OriginalName)
    }

    @Test
    fun remarkDraftHelpers() {
        assertEquals(V4_REMARK_MAX, v4NormalizeRemarkDraft("x".repeat(40)).length)
        assertFalse(v4RemarkChanged("VIP", " VIP "))
        assertTrue(v4RemarkChanged("VIP", ""))
        assertTrue(v4RemarkChanged(null, "nuevo"))
        assertFalse(v4RemarkChanged(null, "  "))
    }

    // endregion

    // region 黑名单

    @Test
    fun blockedRowsSubtitle() {
        val rows =
            v4BlockedRows(
                listOf(BlockedUser("1", "promo", "Promo", blockedAt = "2026-11-12T08:00:00Z"), BlockedUser("2", "tomas")),
                ZoneOffset.UTC,
            )
        assertEquals(listOf("@promo · 2026-11-12", "@tomas"), rows.map { it.subtitle })
        assertEquals("tomas", rows[1].user.displayName)
    }

    private class FakeBlocked(var fail: Boolean = false) : BlockedRepository {
        override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = MutableStateFlow(null)
        val users = mutableListOf<BlockedUser>()

        override suspend fun listBlocked(): List<BlockedUser> = users.toList()

        override suspend fun blockUser(userId: String) {
            if (fail) throw NetworkFailure(statusCode = 500, message = "boom")
            users += BlockedUser(userId, "acc-$userId")
        }

        override suspend fun unblockUser(userId: String) {
            if (fail) throw NetworkFailure(statusCode = 500, message = "boom")
            users.removeAll { it.userId == userId }
        }
    }

    @Test
    fun blockAndUnblockThroughViewModel() = runTest {
        val repo = FakeBlocked()
        val viewModel = BlockedUsersViewModel(repo)
        var blocked: Boolean? = null
        viewModel.block("u1", "acc-u1", "Uno") { blocked = it }
        advanceUntilIdle()
        assertEquals(true, blocked)
        assertTrue(viewModel.isBlocked("u1"))
        var unblocked: Boolean? = null
        viewModel.unblock("u1") { unblocked = it }
        advanceUntilIdle()
        assertEquals(true, unblocked)
        assertFalse(viewModel.isBlocked("u1"))
        repo.fail = true
        viewModel.block("u2") { blocked = it }
        advanceUntilIdle()
        assertEquals(false, blocked)
        assertFalse(viewModel.isBlocked("u2"))
        assertTrue(viewModel.uiState.value.errorMessage != null)
        viewModel.block("") { blocked = it }
        advanceUntilIdle()
    }

    // endregion
}
