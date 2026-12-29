package com.redcode.im.androidapp.data.usersettings

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull

// 019 FR-034：隐私例外名单（`GET /users/me/privacy-exceptions?rule=`、`PUT /users/me/privacy-exceptions/{rule}`），
// 契约见 `specs/019-messaging-gaps/contracts/deletion-and-privacy.md` 第 5.2 节。服务端不推事件，进入隐私页时重新读取。

/** 例外规则：1 手机号可见、2 按手机号找到我、3 拉我进群。 */
enum class PrivacyExceptionRule(val wire: Int) {
    PhoneVisibility(1),
    PhoneSearch(2),
    GroupInvite(3),
    ;

    companion object {
        fun fromWire(value: Int?): PrivacyExceptionRule? = entries.firstOrNull { it.wire == value }
    }
}

/** 一条规则的两份名单（互斥）。 */
data class PrivacyExceptionList(
    val rule: PrivacyExceptionRule,
    val alwaysAllow: List<String> = emptyList(),
    val neverAllow: List<String> = emptyList(),
) {
    val isEmpty: Boolean get() = alwaysAllow.isEmpty() && neverAllow.isEmpty()

    /**
     * 把 [userIds] 放进“总是允许”（[allow] 为 true）或“从不允许”名单：同时从另一份名单移除（保持互斥），去重保序。
     */
    fun adding(userIds: Collection<String>, allow: Boolean): PrivacyExceptionList {
        val ids = userIds.map(String::trim).filter(String::isNotEmpty).distinct()
        return if (allow) {
            copy(alwaysAllow = (alwaysAllow + ids).distinct(), neverAllow = neverAllow - ids.toSet())
        } else {
            copy(neverAllow = (neverAllow + ids).distinct(), alwaysAllow = alwaysAllow - ids.toSet())
        }
    }

    fun removing(userId: String): PrivacyExceptionList = copy(alwaysAllow = alwaysAllow - userId, neverAllow = neverAllow - userId)

    fun toBody(): JsonObject =
        JsonObject(
            mapOf(
                "always_allow" to JsonArray(alwaysAllow.map(::JsonPrimitive)),
                "never_allow" to JsonArray(neverAllow.map(::JsonPrimitive)),
            ),
        )
}

/** 写入前的本地校验（与服务端 400/42201 的规则一致，避免无谓请求）。 */
object PrivacyExceptionRules {
    const val MAX_PER_LIST = 200

    sealed interface Issue {
        data object TooMany : Issue

        data object Overlap : Issue

        data object ContainsSelf : Issue
    }

    fun validate(list: PrivacyExceptionList, selfUserId: String?): Issue? {
        if (list.alwaysAllow.distinct().size > MAX_PER_LIST || list.neverAllow.distinct().size > MAX_PER_LIST) return Issue.TooMany
        if (list.alwaysAllow.toSet().intersect(list.neverAllow.toSet()).isNotEmpty()) return Issue.Overlap
        if (selfUserId != null && (selfUserId in list.alwaysAllow || selfUserId in list.neverAllow)) return Issue.ContainsSelf
        return null
    }
}

object PrivacyExceptionsJson {
    /** 解码 `{ "rule": 3, "always_allow": [...], "never_allow": [...] }`；规则不认识时返回 null。 */
    fun rule(element: JsonElement?): PrivacyExceptionList? {
        val obj = element as? JsonObject ?: return null
        val rule = PrivacyExceptionRule.fromWire((obj["rule"] as? JsonPrimitive)?.let { it.intOrNull ?: it.contentOrNull?.toIntOrNull() }) ?: return null
        return PrivacyExceptionList(rule, ids(obj["always_allow"]), ids(obj["never_allow"]))
    }

    /** 解码 `{ "rules": [...] }`；没有记录的规则补空名单。 */
    fun rules(element: JsonElement?): Map<PrivacyExceptionRule, PrivacyExceptionList> {
        val parsed = ((element as? JsonObject)?.get("rules") as? JsonArray)?.mapNotNull(::rule).orEmpty().associateBy { it.rule }
        return PrivacyExceptionRule.entries.associateWith { parsed[it] ?: PrivacyExceptionList(it) }
    }

    private fun ids(element: JsonElement?): List<String> =
        (element as? JsonArray)
            ?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull?.trim()?.takeIf(String::isNotEmpty) }
            ?.distinct()
            .orEmpty()
}

interface PrivacyExceptionsRepository {
    /** [rule] 为 null 时读取全部三条规则。 */
    suspend fun fetch(rule: PrivacyExceptionRule? = null): Map<PrivacyExceptionRule, PrivacyExceptionList>

    /** 整体替换并返回服务端保存结果（去重后）。 */
    suspend fun replace(list: PrivacyExceptionList): PrivacyExceptionList
}

class HttpPrivacyExceptionsRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : PrivacyExceptionsRepository {
    private fun token(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw NetworkFailure(statusCode = 401, message = "HTTP 401")

    override suspend fun fetch(rule: PrivacyExceptionRule?): Map<PrivacyExceptionRule, PrivacyExceptionList> {
        val path = if (rule == null) PATH else "$PATH?rule=${rule.wire}"
        val all = PrivacyExceptionsJson.rules(apiClient.get<JsonElement>(APIEndpoint(HTTPMethod.GET, path), bearerToken = token()))
        return if (rule == null) all else mapOf(rule to (all[rule] ?: PrivacyExceptionList(rule)))
    }

    override suspend fun replace(list: PrivacyExceptionList): PrivacyExceptionList {
        val response =
            apiClient.send<JsonElement>(
                APIEndpoint(HTTPMethod.PUT, "$PATH/${list.rule.wire}"),
                bearerToken = token(),
                body = list.toBody().toString(),
            )
        return PrivacyExceptionsJson.rule(response) ?: list
    }

    private companion object {
        const val PATH = "/users/me/privacy-exceptions"
    }
}
