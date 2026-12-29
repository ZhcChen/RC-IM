package com.redcode.im.androidapp.data.entitlements

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import java.net.ConnectException
import java.time.Instant
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

// 023 T005：兑换码规范化、接口解析与错误码映射。
class RedeemCodesTest {
    // region 规范化与分组

    @Test
    fun normalize_stripsWhitespaceDashesAndUppercases() {
        assertEquals("ABCDEFGHJKMNPQRS", RedeemCodeFormat.normalize("  abcd-efgh jkmn-pqrs \n"))
        assertEquals("ABCD", RedeemCodeFormat.normalize("a-b c\td"))
        assertEquals("", RedeemCodeFormat.normalize(" - - "))
        // 与服务端一致：全角转半角、下划线 / 各类 dash / 长音符 / 零宽字符都去掉、只转 ASCII 大写
        assertEquals("ABCD1234", RedeemCodeFormat.normalize("\uFF21\uFF42\uFF43\uFF24\uFF0D\uFF11\u30002_3\u20144"))
        assertEquals("ABCDEFGH", RedeemCodeFormat.normalize("AB\u30FCCD\u200DEF\u2060GH\uFF70\uFEFF"))
        // 带分隔符的长码：先去分隔符再截断，不截掉有效字符
        val long = "ABCD_EFGH_JKMN_PQRS_TUVW_XYZ2_3456_789A"
        assertEquals("ABCDEFGHJKMNPQRSTUVWXYZ23456789A", RedeemCodeFormat.normalizeInput(long))
    }

    @Test
    fun normalizeInput_capsAtMaxLength() {
        assertEquals(RedeemCodeFormat.MAX_LENGTH, RedeemCodeFormat.normalizeInput("a".repeat(40)).length)
    }

    @Test
    fun display_groupsByFour() {
        assertEquals("ABCD-EFGH-JKMN-PQRS", RedeemCodeFormat.display("ABCDEFGHJKMNPQRS"))
        assertEquals("ABCD-EF", RedeemCodeFormat.display("ABCDEF"))
        assertEquals("ABCD", RedeemCodeFormat.display("ABCD"))
        assertEquals("", RedeemCodeFormat.display(""))
    }

    @Test
    fun offsetMapping_roundTripsAndSkipsDashes() {
        val code = "ABCDEFGHJK"
        val shown = RedeemCodeFormat.display(code) // ABCD-EFGH-JK
        for (i in 0..code.length) {
            val d = RedeemCodeFormat.displayOffset(i, code.length)
            assertTrue("offset $i -> $d", d in 0..shown.length)
            assertEquals(i, RedeemCodeFormat.normalizedOffset(d, code.length))
        }
        assertEquals(4, RedeemCodeFormat.displayOffset(4, code.length)) // 第一个 `-` 之前
        assertEquals(6, RedeemCodeFormat.displayOffset(5, code.length)) // 跨过 `-`
        assertEquals(4, RedeemCodeFormat.normalizedOffset(5, code.length)) // 光标落在 `-` 之后
        assertEquals(shown.length, RedeemCodeFormat.displayOffset(code.length, code.length))
    }

    // endregion

    // region 成功响应解析

    @Test
    fun parse_successWithExpiry() {
        val result =
            RedeemResultJson.parse(
                """{"reward_type":"subscription_plan","plan":{"code":"zh_customer","name":"中文客户套餐"},
                   "duration_days":30,"expires_at":"2027-01-06T08:00:00Z","permanent":false,"extended":true}""",
            )
        assertEquals("subscription_plan", result.rewardType)
        assertEquals("zh_customer", result.planCode)
        assertEquals("中文客户套餐", result.planName)
        assertEquals(30, result.durationDays)
        assertEquals(Instant.parse("2027-01-06T08:00:00Z"), result.expiresAt)
        assertFalse(result.permanent)
        assertTrue(result.extended)
    }

    @Test
    fun parse_permanentAndEnvelope() {
        val result =
            RedeemResultJson.parse(
                """{"success":true,"data":{"reward_type":"subscription_plan","plan":{"code":"zh_customer","name":"中文客户套餐"},
                   "duration_days":null,"expires_at":null,"permanent":true,"extended":false}}""",
            )
        assertNull(result.durationDays)
        assertNull(result.expiresAt)
        assertTrue(result.permanent)
        assertFalse(result.extended)
    }

    @Test
    fun parse_offsetTimestamp() {
        val result = RedeemResultJson.parse("""{"reward_type":"subscription_plan","plan":{"code":"p"},"expires_at":"2027-01-06T16:00:00+08:00","permanent":false}""")
        assertEquals(Instant.parse("2027-01-06T08:00:00Z"), result.expiresAt)
        assertNull(result.planName)
    }

    @Test
    fun entitlementsParse_readsPlansWithNameAndExpiry() {
        val parsed =
            EntitlementsJson.parse(
                """{"entitlements":{},"plans":[
                    {"code":"zh_customer","name":"中文客户套餐","starts_at":"2026-12-01T00:00:00Z","expires_at":"2027-01-01T00:00:00Z"},
                    {"code":"vip","name":"VIP","starts_at":"2026-12-01T00:00:00Z","expires_at":null},
                    {"name":"无代码"}]}""",
            )
        assertEquals(listOf("zh_customer", "vip"), parsed.planCodes)
        assertEquals(2, parsed.plans.size)
        assertEquals("中文客户套餐", parsed.plans[0].name)
        assertEquals(Instant.parse("2027-01-01T00:00:00Z"), parsed.plans[0].expiresAt)
        assertTrue(parsed.plans[1].permanent)
        assertTrue(EntitlementsJson.parse("""{"entitlements":{}}""").plans.isEmpty())
    }

    // endregion

    // region 接口与错误码

    private val session = MutableStateFlow<AuthSession?>(AuthSession(AuthUser("u1", "alice", "Alice"), TokenPair("token", "refresh")))

    private class FakeTransport(private val respond: (HttpRequest) -> HttpResponse) : HttpTransport {
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return respond(request)
        }
    }

    private fun remote(transport: HttpTransport) =
        HttpRedeemCodeRemote(APIClient(RedCodeEnvironment.localEmulator(), transport, upgradeSignal = null), session)

    private suspend fun errorFor(response: HttpResponse): RedeemError {
        val remote = remote(FakeTransport { response })
        try {
            remote.redeem("ABCD")
            fail("expected failure")
            error("unreachable")
        } catch (e: Exception) {
            return RedeemError.from(e)
        }
    }

    private fun body(code: Int, extra: String = "") = """{"code":$code,"message":"x"$extra}"""

    @Test
    fun redeem_postsNormalizedCodeWithClientHeaders() =
        runTest {
            val transport =
                FakeTransport {
                    HttpResponse(200, """{"reward_type":"subscription_plan","plan":{"code":"zh_customer","name":"中文客户套餐"},"duration_days":30,"expires_at":"2027-01-06T08:00:00Z","permanent":false,"extended":false}""")
                }
            val result = remote(transport).redeem("ABCDEFGHJKMNPQRS")
            val request = transport.requests.single()
            assertEquals(HTTPMethod.POST, request.method)
            assertEquals("http://10.0.2.2:8010/api/redeem-codes/redeem", request.url)
            assertEquals("""{"code":"ABCDEFGHJKMNPQRS"}""", request.body)
            assertEquals("Bearer token", request.headers["Authorization"])
            assertEquals("android", request.headers["X-Client-Platform"])
            assertTrue(!request.headers["X-Client-Version"].isNullOrBlank())
            assertEquals("中文客户套餐", result.planName)
        }

    @Test
    fun errors_mapEveryContractCode() =
        runTest {
            assertEquals(RedeemError.NotFound, errorFor(HttpResponse(404, body(40430))))
            assertEquals(RedeemError.AlreadyRedeemed, errorFor(HttpResponse(409, body(40931))))
            assertEquals(RedeemError.AlreadyPermanent, errorFor(HttpResponse(409, body(40932))))
            assertEquals(RedeemError.PlanUnavailable, errorFor(HttpResponse(409, body(40933))))
            assertEquals(RedeemError.Expired, errorFor(HttpResponse(410, body(41031))))
            assertEquals(RedeemError.Exhausted, errorFor(HttpResponse(410, body(41032))))
            assertEquals(RedeemError.Voided, errorFor(HttpResponse(410, body(41033))))
            assertEquals(RedeemError.InvalidFormat, errorFor(HttpResponse(422, body(42201))))
        }

    @Test
    fun notStarted_readsStartsAtFromTopLevelOrDetails() =
        runTest {
            val at = Instant.parse("2027-02-01T00:00:00Z")
            assertEquals(RedeemError.NotStarted(at), errorFor(HttpResponse(409, body(40930, ""","starts_at":"2027-02-01T00:00:00Z""""))))
            assertEquals(
                RedeemError.NotStarted(at),
                errorFor(HttpResponse(409, body(40930, ""","details":{"starts_at":"2027-02-01T00:00:00Z"}"""))),
            )
            assertEquals(RedeemError.NotStarted(null), errorFor(HttpResponse(409, body(40930))))
        }

    @Test
    fun rateLimit_readsRetryAfterHeader() =
        runTest {
            assertEquals(RedeemError.RateLimited(120), errorFor(HttpResponse(429, body(42901), headers = mapOf("retry-after" to "120"))))
            assertEquals(RedeemError.RateLimited(null), errorFor(HttpResponse(429, body(42901))))
            // HTTP 日期形式不解析，按缺失处理。
            assertEquals(
                RedeemError.RateLimited(null),
                errorFor(HttpResponse(429, body(42901), headers = mapOf("retry-after" to "Wed, 21 Oct 2015 07:28:00 GMT"))),
            )
            // 没有业务码的 429 也按限流。
            assertEquals(RedeemError.RateLimited(5), errorFor(HttpResponse(429, "", headers = mapOf("retry-after" to "5"))))
        }

    @Test
    fun missingRoute_serverAndNetworkFailures() =
        runTest {
            // 服务端未上线：axum 默认 404 / 405 无业务码。
            assertEquals(RedeemError.ServiceMissing, errorFor(HttpResponse(404, "")))
            assertEquals(RedeemError.ServiceMissing, errorFor(HttpResponse(405, "")))
            assertEquals(RedeemError.Server, errorFor(HttpResponse(502, "<html>bad gateway</html>")))
            assertEquals(RedeemError.Unknown(409, 40999), errorFor(HttpResponse(409, body(40999))))

            val offline = remote(FakeTransport { throw ConnectException("refused") })
            val error = runCatching { offline.redeem("ABCD") }.exceptionOrNull()!!
            assertEquals(RedeemError.Network, RedeemError.from(error))
        }

    @Test
    fun redeem_withoutSessionFailsAsUnknown401() =
        runTest {
            val transport = FakeTransport { HttpResponse(200, "{}") }
            val remote = HttpRedeemCodeRemote(APIClient(RedCodeEnvironment.localEmulator(), transport, upgradeSignal = null), MutableStateFlow(null))
            val error = runCatching { remote.redeem("ABCD") }.exceptionOrNull()!!
            assertEquals(RedeemError.Unknown(401, null), RedeemError.from(error))
            assertTrue(transport.requests.isEmpty())
        }

    // endregion
}
