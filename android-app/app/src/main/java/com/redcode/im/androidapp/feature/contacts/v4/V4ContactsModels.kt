package com.redcode.im.androidapp.feature.contacts.v4

import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.ContactRelation
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.feature.auth.composePhoneAccountName
import com.redcode.im.androidapp.feature.auth.filterPhoneLocalNumber
import com.redcode.im.androidapp.feature.chat.v4.v4SearchFold
import com.redcode.im.androidapp.feature.contacts.ContactIndexLetters
import com.redcode.im.androidapp.feature.contacts.NameLatinizer
import com.redcode.im.androidapp.feature.contacts.contactSectionLetter
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter

// v4 联系人模块的纯逻辑（011 T028 Android）：名字（备注优先、保留原昵称）、目录分组与索引、搜索、
// 好友申请行状态、添加好友输入与结果卡片、资料页（关系 / 主按钮 / 信息行按服务端字段显示）、黑名单行。
// 不依赖 Compose，全部在 JVM 单测里验证。隐私规则全部由服务端执行：客户端只按返回字段显示，缺字段不显示。

// region 名字

/** 主显示名：备注优先，其次昵称，最后账号（[Contact.displayName] 已按此合成）。 */
val Contact.v4MainName: String
    get() {
        val base = remark?.trim()?.takeIf { it.isNotEmpty() } ?: nickname?.trim()?.takeIf { it.isNotEmpty() } ?: return displayName
        // 019 FR-015：已注销联系人显示“昵称（已注销）”（[displayName] 已带标注）。
        return if (accountDeleted) {
            com.redcode.im.androidapp.ui.i18n.AppText.string(com.redcode.im.androidapp.R.string.v4_019c_name_account_deleted, base)
        } else {
            base
        }
    }

/** 有备注时保留的原昵称（与备注相同或未知时不显示）。 */
val Contact.v4OriginalName: String?
    get() {
        val remarkText = remark?.trim()?.takeIf { it.isNotEmpty() } ?: return null
        val original = nickname?.trim()?.takeIf { it.isNotEmpty() } ?: displayName.trim().takeIf { it.isNotEmpty() && it != accountName }
        return original?.takeIf { it != remarkText }
    }

/** 非好友（或资料卡上方标题）用对方昵称；好友用备注优先。 */
fun Contact.v4TitleName(isFriend: Boolean): String =
    if (isFriend) v4MainName else nickname?.trim()?.takeIf { it.isNotEmpty() } ?: displayName

// endregion

// region 目录

data class V4ContactSection(val letter: String, val contacts: List<Contact>)

/** 右侧字母索引的一项：[enabled] 为 false 时显示为灰色且不可点。 */
data class V4IndexEntry(val letter: String, val enabled: Boolean)

/**
 * 联系人 Tab 内容：无搜索词时按字母分组（汉字经 [latinizer] 转拼音取首字母，非字母归 `#` 排最后）；
 * 有搜索词时为平铺的搜索结果（备注 / 昵称 / 账号，忽略大小写与重音，前导 `@` 忽略）。
 */
data class V4ContactDirectory(
    val sections: List<V4ContactSection>,
    val searchResults: List<Contact>?,
    val total: Int,
) {
    val isSearching: Boolean get() = searchResults != null

    val index: List<V4IndexEntry>
        get() {
            val available = sections.map { it.letter }.toSet()
            return ContactIndexLetters.map { V4IndexEntry(it, it in available) }
        }
}

fun v4SearchKey(query: String): String = v4SearchFold(query.trim().removePrefix("@").trim())

fun v4ContactMatches(contact: Contact, key: String): Boolean =
    key.isEmpty() ||
        listOf(contact.remark, contact.nickname, contact.displayName, contact.accountName)
            .any { !it.isNullOrBlank() && v4SearchFold(it).contains(key) }

internal fun v4ContactDirectory(
    contacts: List<Contact>,
    query: String,
    latinizer: NameLatinizer = NameLatinizer.Identity,
): V4ContactDirectory {
    val key = v4SearchKey(query)
    fun sortKey(contact: Contact) = v4SearchFold(runCatching { latinizer.latinize(contact.v4MainName) }.getOrDefault(contact.v4MainName))
    if (key.isNotEmpty()) {
        val hits = contacts.filter { v4ContactMatches(it, key) }.sortedWith(compareBy<Contact>(::sortKey).thenBy { it.userId })
        return V4ContactDirectory(sections = emptyList(), searchResults = hits, total = contacts.size)
    }
    val sections =
        contacts
            .groupBy { v4SectionLetter(it.v4MainName, latinizer) }
            .map { (letter, list) -> V4ContactSection(letter, list.sortedWith(compareBy<Contact>(::sortKey).thenBy { it.userId })) }
            .sortedWith(compareBy<V4ContactSection> { it.letter == "#" }.thenBy { it.letter })
    return V4ContactDirectory(sections = sections, searchResults = null, total = contacts.size)
}

/** 分组字母：先转拉丁（汉字拼音），再去掉重音（Á → A，与原型 `fold` 一致）；非字母归 `#`。 */
internal fun v4SectionLetter(name: String, latinizer: NameLatinizer = NameLatinizer.Identity): String =
    contactSectionLetter(v4SearchFold(runCatching { latinizer.latinize(name.trim()) }.getOrDefault(name.trim())), NameLatinizer.Identity)

/** 收到的待处理好友申请数（联系人页“新的朋友”角标）。 */
fun v4PendingIncomingCount(requests: List<FriendRequest>): Int =
    requests.count { it.isIncoming && it.status == FriendRequestStatus.Pending }

// endregion

// region 好友申请

enum class V4RequestTail {
    /** 收到的待处理：拒绝 / 同意两个按钮。 */
    RespondButtons,

    /** 发出的待处理：等待验证（后台允许时可撤回）。 */
    Waiting,
    Accepted,
    Declined,
    Withdrawn,
}

data class V4RequestRow(
    val request: FriendRequest,
    val tail: V4RequestTail,
    /** 发出的待处理申请是否显示“撤回”（后台开关）。 */
    val canWithdraw: Boolean,
)

fun v4RequestRows(requests: List<FriendRequest>, incoming: Boolean, withdrawEnabled: Boolean): List<V4RequestRow> =
    requests
        .filter { it.isIncoming == incoming }
        .sortedWith(compareBy<FriendRequest> { it.status != FriendRequestStatus.Pending }.thenByDescending { it.createdAt.orEmpty() })
        .map { request ->
            val tail =
                when (request.status) {
                    FriendRequestStatus.Pending -> if (incoming) V4RequestTail.RespondButtons else V4RequestTail.Waiting
                    FriendRequestStatus.Accepted -> V4RequestTail.Accepted
                    FriendRequestStatus.Declined -> V4RequestTail.Declined
                    FriendRequestStatus.Withdrawn -> V4RequestTail.Withdrawn
                }
            V4RequestRow(request, tail, canWithdraw = !incoming && withdrawEnabled && request.status == FriendRequestStatus.Pending)
        }

// 011 T038（原中文特供版 D21，2026-12-02 改为四端通用功能，不读权益 `contacts.request_conversion_stats`）：
// 已处理申请显示处理时间、按处理日期分组，组标题带“当日通过 N 人”。行为对齐 v3
// `desktop-flutter/lib/features/contacts/contacts_request_dates.dart`；待处理申请保持原有分区。

private fun parseRequestInstant(value: String?): Instant? =
    value?.let { runCatching { Instant.parse(it) }.getOrNull() ?: runCatching { java.time.OffsetDateTime.parse(it).toInstant() }.getOrNull() }

/** 已处理申请的“发生时间”：处理时间 `responded_at`，缺失时退回收到时间（同 v3 `requestEventTime`）。 */
internal fun FriendRequest.v4HandledInstant(): Instant? = parseRequestInstant(respondedAt) ?: parseRequestInstant(createdAt)

/**
 * 申请行内时间：今天 / 昨天 HH:mm，本年 MM-dd HH:mm，跨年 yyyy-MM-dd（本地时区）。
 * 待处理行与已处理行同一格式（对齐 v3 `requestTimeLabel` 与 iOS / macOS `FriendRequestDates.timeText`，T038 审查第 4 条）。
 */
sealed interface V4HandledTime {
    data class Today(val clock: String) : V4HandledTime
    data class Yesterday(val clock: String) : V4HandledTime
    data class Text(val text: String) : V4HandledTime
}

private val clockFormat: DateTimeFormatter = DateTimeFormatter.ofPattern("HH:mm")

/** 时钟偏差导致的“未来”时间按今天显示（同 v3）。 */
private fun v4RequestTimeLabel(instant: Instant, now: Instant, zone: ZoneId): V4HandledTime {
    val at = instant.atZone(zone)
    val today = now.atZone(zone).toLocalDate()
    val day = at.toLocalDate()
    val clock = at.format(clockFormat)
    return when {
        !day.isBefore(today) -> V4HandledTime.Today(clock)
        day == today.minusDays(1) -> V4HandledTime.Yesterday(clock)
        day.year == today.year -> V4HandledTime.Text(at.format(DateTimeFormatter.ofPattern("MM-dd HH:mm")))
        else -> V4HandledTime.Text(at.format(DateTimeFormatter.ofPattern("yyyy-MM-dd")))
    }
}

/** 已处理申请的处理时间；待处理返回 null（待处理行用 [v4RequestRowTime]）。 */
fun v4HandledTime(request: FriendRequest, now: Instant, zone: ZoneId = ZoneId.systemDefault()): V4HandledTime? {
    if (request.isPending) return null
    return request.v4HandledInstant()?.let { v4RequestTimeLabel(it, now, zone) }
}

/** 申请行显示的时间：待处理按收到时间，已处理按处理时间（缺失退回收到时间），格式相同（同 v3 `requestEventTime`）。 */
fun v4RequestRowTime(request: FriendRequest, now: Instant, zone: ZoneId = ZoneId.systemDefault()): V4HandledTime? =
    if (request.isPending) {
        parseRequestInstant(request.createdAt)?.let { v4RequestTimeLabel(it, now, zone) }
    } else {
        v4HandledTime(request, now, zone)
    }

/** 分组标题的日期：今天 / 昨天 / 本年（月、日）/ 跨年（年、月、日）；具体写法按界面语言由资源决定。 */
sealed interface V4RequestDayLabel {
    data object Today : V4RequestDayLabel
    data object Yesterday : V4RequestDayLabel
    data class ThisYear(val month: Int, val day: Int) : V4RequestDayLabel
    data class WithYear(val year: Int, val month: Int, val day: Int) : V4RequestDayLabel
}

fun v4RequestDayLabel(day: LocalDate, today: LocalDate): V4RequestDayLabel =
    when {
        !day.isBefore(today) -> V4RequestDayLabel.Today
        day == today.minusDays(1) -> V4RequestDayLabel.Yesterday
        day.year == today.year -> V4RequestDayLabel.ThisYear(day.monthValue, day.dayOfMonth)
        else -> V4RequestDayLabel.WithYear(day.year, day.monthValue, day.dayOfMonth)
    }

/** 当日通过人数口径：别人加我、我点了通过（`is_incoming && accepted`），且有服务端处理时间。 */
fun FriendRequest.v4CountsAsAcceptedIncoming(): Boolean =
    isIncoming && status == FriendRequestStatus.Accepted && parseRequestInstant(respondedAt) != null

/** 一个处理日期分组；[day] 为 null 表示处理时间与收到时间都缺失或无法解析，放在最后、不显示标题。 */
data class V4RequestDayGroup(
    val day: LocalDate?,
    val rows: List<V4RequestRow>,
    val acceptedIncoming: Int,
)

data class V4RequestSections(
    /** 待处理申请：保持原有分区与排序。 */
    val pending: List<V4RequestRow>,
    /** 已处理申请：按处理日期（本地）分组，新日期在前，组内按处理时间倒序。 */
    val days: List<V4RequestDayGroup>,
)

fun v4RequestSections(rows: List<V4RequestRow>, zone: ZoneId = ZoneId.systemDefault()): V4RequestSections {
    val pending = rows.filter { it.request.isPending }
    val handled =
        rows
            .filterNot { it.request.isPending }
            .map { it to it.request.v4HandledInstant() }
            // 处理时间相同的保持传入顺序（稳定排序，同 v3 与 iOS / macOS；T038 审查第 6 条）。
            .sortedWith(compareByDescending<Pair<V4RequestRow, Instant?>, Instant?>(nullsFirst()) { it.second })
    val byDay = LinkedHashMap<LocalDate?, MutableList<V4RequestRow>>()
    handled.forEach { (row, at) -> byDay.getOrPut(at?.atZone(zone)?.toLocalDate()) { mutableListOf() }.add(row) }
    val days =
        byDay.entries
            .sortedByDescending { it.key?.toEpochDay() ?: Long.MIN_VALUE }
            .map { (day, list) -> V4RequestDayGroup(day, list, list.count { it.request.v4CountsAsAcceptedIncoming() }) }
    return V4RequestSections(pending, days)
}

// endregion

// region 添加好友

/** 搜索方式：后台配置了账号手机号规则时默认“手机号”，否则只有“用户名 / ID”。 */
enum class V4AddFriendMode { Phone, Username }

fun v4AddFriendModes(rule: AccountPhoneRule?): List<V4AddFriendMode> =
    if (rule != null) listOf(V4AddFriendMode.Phone, V4AddFriendMode.Username) else listOf(V4AddFriendMode.Username)

sealed interface V4AddFriendInput {
    /** 可以搜索：发给 `/users/search` 的关键字。 */
    data class Keyword(val keyword: String) : V4AddFriendInput

    data object PhoneEmpty : V4AddFriendInput

    data class PhoneLength(val expected: Int, val actual: Int) : V4AddFriendInput

    data object UsernameEmpty : V4AddFriendInput

    data object Self : V4AddFriendInput
}

/**
 * 校验输入并生成搜索关键字。手机号模式按后台规则补区号（与注册账号格式一致，纯数字关键字由服务端按
 * “通过手机号找到我”过滤）；用户名模式去掉前导 `@`，原样搜索（昵称 / 账号）。输入是自己的账号时直接提示。
 */
fun v4AddFriendInput(mode: V4AddFriendMode, raw: String, rule: AccountPhoneRule?, selfAccount: String): V4AddFriendInput {
    val keyword =
        when (mode) {
            V4AddFriendMode.Phone -> {
                val phoneRule = rule ?: return v4AddFriendInput(V4AddFriendMode.Username, raw, null, selfAccount)
                val local = filterPhoneLocalNumber(raw, phoneRule)
                if (local.isEmpty()) return V4AddFriendInput.PhoneEmpty
                if (local.length != phoneRule.localLength) return V4AddFriendInput.PhoneLength(phoneRule.localLength, local.length)
                composePhoneAccountName(local, phoneRule)
            }
            V4AddFriendMode.Username -> raw.trim().removePrefix("@").trim().ifEmpty { return V4AddFriendInput.UsernameEmpty }
        }
    if (selfAccount.isNotBlank() && keyword.equals(selfAccount.trim(), ignoreCase = true)) return V4AddFriendInput.Self
    return V4AddFriendInput.Keyword(keyword)
}

/** 结果卡片按钮（原型 `addCard`）。 */
enum class V4AddFriendAction { Message, Sent, Pending, Accept, Add, Self }

fun v4AddFriendAction(relation: ContactRelation, justSent: Boolean): V4AddFriendAction =
    when {
        relation == ContactRelation.Self -> V4AddFriendAction.Self
        relation == ContactRelation.Friend -> V4AddFriendAction.Message
        justSent -> V4AddFriendAction.Sent
        relation == ContactRelation.OutgoingPending -> V4AddFriendAction.Pending
        relation == ContactRelation.IncomingPending -> V4AddFriendAction.Accept
        else -> V4AddFriendAction.Add
    }

/** 服务端“对方隐私设置不允许添加好友”（HTTP 403，业务码 40303，011 FR-024）。 */
const val FRIEND_REQUEST_NOT_ALLOWED_CODE = 40303

fun Throwable.isFriendRequestNotAllowed(): Boolean =
    generateSequence(this) { it.cause }.take(8).any { it is NetworkFailure && it.statusCode == 403 && it.code == FRIEND_REQUEST_NOT_ALLOWED_CODE }

// endregion

// region 资料页

/** 资料页主操作（原型 `userView` 的 `quick-actions` / `up-cta`）。 */
enum class V4ProfilePrimary {
    /** 好友：发消息 / 静音 / 搜索 / 更多四个快捷钮。 */
    FriendActions,
    Add,
    Pending,
    Accept,
    Unblock,
    None,
}

fun v4ProfilePrimary(relation: ContactRelation, blocked: Boolean, requestSent: Boolean): V4ProfilePrimary =
    when {
        relation == ContactRelation.Self -> V4ProfilePrimary.None
        relation == ContactRelation.Friend -> V4ProfilePrimary.FriendActions
        blocked -> V4ProfilePrimary.Unblock
        requestSent || relation == ContactRelation.OutgoingPending -> V4ProfilePrimary.Pending
        relation == ContactRelation.IncomingPending -> V4ProfilePrimary.Accept
        else -> V4ProfilePrimary.Add
    }

/** 资料页信息区的一行。 */
sealed interface V4ProfileInfoRow {
    data class Remark(val remark: String?) : V4ProfileInfoRow
    data class Username(val username: String) : V4ProfileInfoRow
    data class Phone(val phone: String) : V4ProfileInfoRow
    data class Bio(val text: String) : V4ProfileInfoRow
}

/**
 * 信息行：好友有“备注”行；用户名（账号为空时不显示，如群成员资料仅管理员可见）；手机号只在服务端返回
 * `phone` 时显示（对方可见范围 + 是否联系人由服务端判断，旧服务端无该字段即不显示）；简介非空时显示。
 */
fun v4ProfileInfoRows(contact: Contact, isFriend: Boolean): List<V4ProfileInfoRow> =
    buildList {
        if (isFriend) add(V4ProfileInfoRow.Remark(contact.remark?.trim()?.takeIf { it.isNotEmpty() }))
        contact.accountName.trim().takeIf { it.isNotEmpty() }?.let { add(V4ProfileInfoRow.Username(it)) }
        contact.phone?.trim()?.takeIf { it.isNotEmpty() }?.let { add(V4ProfileInfoRow.Phone(it)) }
        contact.signature?.trim()?.takeIf { it.isNotEmpty() }?.let { add(V4ProfileInfoRow.Bio(it)) }
    }

/** “更多”菜单（原型 `ct-more`，只保留 v3 有能力的项）。 */
enum class V4ProfileMenuItem { EditRemark, Block, Unblock, DeleteFriend, Report }

fun v4ProfileMenu(relation: ContactRelation, blocked: Boolean): List<V4ProfileMenuItem> =
    if (relation == ContactRelation.Self) {
        emptyList()
    } else {
        buildList {
            if (relation == ContactRelation.Friend) add(V4ProfileMenuItem.EditRemark)
            add(if (blocked) V4ProfileMenuItem.Unblock else V4ProfileMenuItem.Block)
            if (relation == ContactRelation.Friend) add(V4ProfileMenuItem.DeleteFriend)
            add(V4ProfileMenuItem.Report)
        }
    }

/** 备注上限（与 v3 编辑框一致）。 */
const val V4_REMARK_MAX = 24

fun v4NormalizeRemarkDraft(value: String): String = value.take(V4_REMARK_MAX)

/** 保存按钮可用：内容与当前备注不同（去首尾空白比较）。 */
fun v4RemarkChanged(current: String?, draft: String): Boolean = (current?.trim().orEmpty()) != draft.trim()

// endregion

// region 黑名单

data class V4BlockedRow(val user: BlockedUser, val subtitle: String)

/** 黑名单行副标题：`@账号 · MM-dd`（时间缺失时只有账号）。 */
fun v4BlockedRows(users: List<BlockedUser>, zone: ZoneId = ZoneId.systemDefault()): List<V4BlockedRow> =
    users.map { user ->
        val date =
            user.blockedAt?.let { raw ->
                (runCatching { Instant.parse(raw) }.getOrNull() ?: runCatching { java.time.OffsetDateTime.parse(raw).toInstant() }.getOrNull())
                    ?.atZone(zone)
                    ?.format(DateTimeFormatter.ofPattern("yyyy-MM-dd"))
            }
        V4BlockedRow(user, listOfNotNull("@${user.username}", date).joinToString(" · "))
    }

// endregion
