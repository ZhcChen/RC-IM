package com.redcode.im.androidapp.data.usersettings

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.SendTranslationTier
import com.redcode.im.androidapp.feature.settings.v4.V4AutoTranslateOptions
import com.redcode.im.androidapp.feature.settings.v4.V4PrivacyExceptionsController
import com.redcode.im.androidapp.feature.settings.v4.V4PrivacyPicker
import com.redcode.im.androidapp.feature.settings.v4.V4UserSettingsController
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 019 FR-030 / FR-034：翻译设置与拉群策略字段、清除目标语言、例外名单编解码与校验。 */
class UserSettings019Test {
    private class Transport(private val responses: ArrayDeque<HttpResponse>) : HttpTransport {
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }

    private fun client(transport: HttpTransport) = APIClient(RedCodeEnvironment("http://127.0.0.1:8010/", "ws://127.0.0.1:8010/ws"), transport = transport)

    private val session = MutableStateFlow<AuthSession?>(AuthSession(AuthUser("me", "me", "Yo"), TokenPair("tok-1", "r")))

    /** 019 T045：JSON 事件缺 019 字段（旧服务端）不覆盖本地；带了字段（含 false）照常覆盖。 */
    @Test
    fun jsonEvent_missing019Fields_doesNotOverrideLocal() {
        val local = UserSettings(translateReceiveAuto = true, translateKeepOriginal = true, groupInvitePolicy = V4PrivacyAudience.Nobody, translateSkipLangs = listOf("zh"))
        val legacy = Json.parseToJsonElement("""{"type":"user_settings_update","notify_group":false,"updated_at":"2026-11-27T10:00:00Z"}""").jsonObject
        val kept = UserSettingsJson.event(legacy, current = local)
        assertTrue(kept.settings.translateReceiveAuto)
        assertTrue(kept.settings.translateKeepOriginal)
        assertEquals(V4PrivacyAudience.Nobody, kept.settings.groupInvitePolicy)
        assertEquals(listOf("zh"), kept.settings.translateSkipLangs)
        assertFalse(kept.settings.notifyGroup)
        assertTrue(kept.needsRefresh)

        val explicit =
            Json.parseToJsonElement(
                """{"type":"user_settings_update","group_invite_policy":0,"translate_receive_auto":false,"translate_keep_original":false,"translate_target_lang":null,"translate_skip_langs":[]}""",
            ).jsonObject
        val applied = UserSettingsJson.event(explicit, current = local)
        assertFalse(applied.settings.translateReceiveAuto)
        assertFalse(applied.settings.translateKeepOriginal)
        assertEquals(V4PrivacyAudience.Everyone, applied.settings.groupInvitePolicy)
        assertEquals(emptyList<String>(), applied.settings.translateSkipLangs)
        assertFalse(applied.needsRefresh)
    }

    @Test
    fun controllerApplyEvent_reportsNeedsRefreshAndKeepsLocal() =
        runTest {
            val transport =
                Transport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(200, """{"translate_receive_auto":true,"translate_keep_original":true,"group_invite_policy":1,"updated_at":"2026-11-27T09:00:00Z"}"""),
                        ),
                    ),
                )
            val controller = V4UserSettingsController(HttpUserSettingsRepository(client(transport), session))
            controller.load()
            val needsRefresh =
                controller.applyEvent(Json.parseToJsonElement("""{"notify_private":false,"updated_at":"2026-11-27T10:00:00Z"}""").jsonObject)
            assertTrue(needsRefresh)
            val settings = controller.state.value.settings!!
            assertTrue(settings.translateReceiveAuto)
            assertEquals(V4PrivacyAudience.Contacts, settings.groupInvitePolicy)
            assertFalse(settings.notifyPrivate)
        }

    @Test
    fun decode_newFieldsWithDefaultsAndNormalization() {
        val defaults = UserSettingsJson.settings(Json.parseToJsonElement("{}"))
        assertEquals(V4PrivacyAudience.Everyone, defaults.groupInvitePolicy)
        assertTrue(defaults.translateReceiveAuto)
        assertTrue(defaults.translateKeepOriginal)
        assertNull(defaults.translateTargetLang)
        assertEquals(emptyList<String>(), defaults.translateSkipLangs)

        val parsed =
            UserSettingsJson.settings(
                Json.parseToJsonElement(
                    """{"group_invite_policy":2,"translate_receive_auto":false,"translate_keep_original":false,"translate_target_lang":"es-MX","translate_skip_langs":["zh-CN","EN","fr","en"]}""",
                ),
            )
        assertEquals(V4PrivacyAudience.Nobody, parsed.groupInvitePolicy)
        assertFalse(parsed.translateReceiveAuto)
        assertFalse(parsed.translateKeepOriginal)
        assertEquals("es", parsed.translateTargetLang)
        // 规范化、去掉非白名单、去重。
        assertEquals(listOf("zh", "en"), parsed.translateSkipLangs)

        // 空串（Protobuf 事件 / 跟随界面语言）与 null 都是 null；越界策略回落默认。
        val cleared = UserSettingsJson.settings(Json.parseToJsonElement("""{"translate_target_lang":"","group_invite_policy":7}"""))
        assertNull(cleared.translateTargetLang)
        assertEquals(V4PrivacyAudience.Everyone, cleared.groupInvitePolicy)
        assertNull(UserSettingsJson.settings(Json.parseToJsonElement("""{"translate_target_lang":null}""")).translateTargetLang)
    }

    @Test
    fun patch_encodesNewFieldsAndExplicitNullForClear() {
        val set = UserSettingsPatch(groupInvitePolicy = V4PrivacyAudience.Contacts, translateTargetLang = "en", translateSkipLangs = listOf("es"), translateReceiveAuto = false)
        val json = set.toJson()
        assertEquals("1", json["group_invite_policy"].toString())
        assertEquals("\"en\"", json["translate_target_lang"].toString())
        assertEquals(listOf("\"es\""), json["translate_skip_langs"]!!.jsonArray.map { it.toString() })
        assertEquals("false", json["translate_receive_auto"].toString())

        val clear = UserSettingsPatch(clearsTranslateTargetLang = true)
        assertFalse(clear.isEmpty)
        assertEquals(JsonNull, clear.toJson()["translate_target_lang"])
        assertEquals(setOf("translate_target_lang"), clear.toJson().keys)
        // 只有清除标记之外什么都没改时，其它字段不出现。
        assertTrue(UserSettingsPatch().isEmpty)

        val base = UserSettings(translateTargetLang = "zh")
        assertNull(base.applying(clear).translateTargetLang)
        assertEquals("en", base.applying(UserSettingsPatch(translateTargetLang = "en")).translateTargetLang)
        assertEquals("zh", base.applying(UserSettingsPatch(notifyGroup = false)).translateTargetLang)
    }

    @Test
    fun rollback_restoresNewFieldsOnlyWhenStillOptimistic() {
        val previous = UserSettings(translateTargetLang = "es", groupInvitePolicy = V4PrivacyAudience.Everyone)
        val patch = UserSettingsPatch(clearsTranslateTargetLang = true, groupInvitePolicy = V4PrivacyAudience.Nobody)
        val optimistic = previous.applying(patch)
        val rolledBack = V4UserSettingsController.rollback(optimistic, optimistic, previous, patch)
        assertEquals("es", rolledBack.translateTargetLang)
        assertEquals(V4PrivacyAudience.Everyone, rolledBack.groupInvitePolicy)
        // 期间被其它端改过的字段不回滚。
        val overwritten = optimistic.copy(groupInvitePolicy = V4PrivacyAudience.Contacts)
        assertEquals(V4PrivacyAudience.Contacts, V4UserSettingsController.rollback(overwritten, optimistic, previous, patch).groupInvitePolicy)
    }

    @Test
    fun update_sendsPatchAndFailedClearRollsBack() =
        runTest {
            val transport =
                Transport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(200, """{"translate_target_lang":"es","updated_at":"2026-11-20T10:00:00Z"}"""),
                            HttpResponse(400, """{"code":42201,"message":"bad"}"""),
                        ),
                    ),
                )
            val controller = V4UserSettingsController(HttpUserSettingsRepository(client(transport), session))
            controller.load()
            assertEquals("es", controller.state.value.settings?.translateTargetLang)
            assertFalse(controller.update(UserSettingsPatch(clearsTranslateTargetLang = true)))
            assertEquals(HTTPMethod.PATCH, transport.requests.last().method)
            assertEquals("""{"translate_target_lang":null}""", transport.requests.last().body)
            assertEquals("es", controller.state.value.settings?.translateTargetLang)
        }

    @Test
    fun groupInvitePicker_mapsPolicyAndExceptionRule() {
        val settings = UserSettings(groupInvitePolicy = V4PrivacyAudience.Contacts)
        assertEquals(1, V4PrivacyPicker.GroupInvite.selectedIndex(settings))
        assertEquals(UserSettingsPatch(groupInvitePolicy = V4PrivacyAudience.Nobody), V4PrivacyPicker.GroupInvite.patch(2))
        assertEquals(PrivacyExceptionRule.GroupInvite, V4PrivacyPicker.GroupInvite.exceptionRule)
        assertEquals(PrivacyExceptionRule.PhoneVisibility, V4PrivacyPicker.Phone.exceptionRule)
        assertNull(V4PrivacyPicker.LastSeen.exceptionRule)
    }

    @Test
    fun autoTranslateOptions_respectEntitlements() {
        assertEquals(listOf("en", "es"), V4AutoTranslateOptions.languages(Entitlements(receiveAutoTranslateDefault = true)))
        assertEquals(listOf("zh", "en", "es"), V4AutoTranslateOptions.languages(Entitlements(translationZh = true)))
        assertFalse(V4AutoTranslateOptions.showsKeepOriginal(Entitlements()))
        assertTrue(V4AutoTranslateOptions.showsKeepOriginal(Entitlements(sendTranslation = SendTranslationTier.Optional)))
        assertEquals(listOf("zh", "es"), V4AutoTranslateOptions.toggleSkip(listOf("es"), "zh"))
        assertEquals(listOf("es"), V4AutoTranslateOptions.toggleSkip(listOf("zh", "es"), "zh"))
        assertEquals("zh", TranslateLanguages.normalize("ZH_tw"))
        assertEquals("es", TranslateLanguages.normalize("es-419"))
        assertNull(TranslateLanguages.normalize("fr"))
        assertEquals(listOf("en", "es", "zh"), TranslateLanguages.normalizeList(List(30) { if (it % 2 == 0) "en-US" else "es" } + List(25) { "zh" } + listOf(null, "")))
    }

    @Test
    fun exceptions_jsonAndListOperations() {
        val all = PrivacyExceptionsJson.rules(Json.parseToJsonElement("""{"rules":[{"rule":3,"always_allow":["a","a"," b "],"never_allow":["c"]},{"rule":9}]}"""))
        assertEquals(3, all.size)
        assertEquals(listOf("a", "b"), all.getValue(PrivacyExceptionRule.GroupInvite).alwaysAllow)
        assertEquals(listOf("c"), all.getValue(PrivacyExceptionRule.GroupInvite).neverAllow)
        assertTrue(all.getValue(PrivacyExceptionRule.PhoneVisibility).isEmpty)

        val list = PrivacyExceptionList(PrivacyExceptionRule.GroupInvite, alwaysAllow = listOf("a"), neverAllow = listOf("c"))
        // 加入一份名单时从另一份移除（互斥）。
        val moved = list.adding(listOf("c", "d"), allow = true)
        assertEquals(listOf("a", "c", "d"), moved.alwaysAllow)
        assertEquals(emptyList<String>(), moved.neverAllow)
        assertEquals(listOf("c", "d"), moved.removing("a").alwaysAllow)
        val body = list.toBody()
        assertEquals(setOf("always_allow", "never_allow"), body.keys)
    }

    @Test
    fun exceptions_validationMatchesServerRules() {
        val rule = PrivacyExceptionRule.PhoneSearch
        assertNull(PrivacyExceptionRules.validate(PrivacyExceptionList(rule, List(200) { "u$it" }, listOf("x")), "me"))
        assertEquals(PrivacyExceptionRules.Issue.TooMany, PrivacyExceptionRules.validate(PrivacyExceptionList(rule, List(201) { "u$it" }), "me"))
        assertEquals(PrivacyExceptionRules.Issue.Overlap, PrivacyExceptionRules.validate(PrivacyExceptionList(rule, listOf("a"), listOf("a")), "me"))
        assertEquals(PrivacyExceptionRules.Issue.ContainsSelf, PrivacyExceptionRules.validate(PrivacyExceptionList(rule, neverAllow = listOf("me")), "me"))
    }

    @Test
    fun exceptionsRepository_getAndPut() =
        runTest {
            val transport =
                Transport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(200, """{"rules":[{"rule":1,"always_allow":["a"],"never_allow":[]}]}"""),
                            HttpResponse(200, """{"rule":3,"always_allow":["b"],"never_allow":["c"]}"""),
                        ),
                    ),
                )
            val repository = HttpPrivacyExceptionsRepository(client(transport), session)
            val one = repository.fetch(PrivacyExceptionRule.PhoneVisibility)
            assertEquals("http://127.0.0.1:8010/users/me/privacy-exceptions?rule=1", transport.requests[0].url)
            assertEquals(listOf("a"), one.getValue(PrivacyExceptionRule.PhoneVisibility).alwaysAllow)
            val saved = repository.replace(PrivacyExceptionList(PrivacyExceptionRule.GroupInvite, listOf("b", "b"), listOf("c")))
            assertEquals(HTTPMethod.PUT, transport.requests[1].method)
            assertEquals("http://127.0.0.1:8010/users/me/privacy-exceptions/3", transport.requests[1].url)
            assertEquals("Bearer tok-1", transport.requests[1].headers["Authorization"])
            val sent = Json.parseToJsonElement(transport.requests[1].body!!).jsonObject
            assertEquals(2, sent["always_allow"]!!.jsonArray.size)
            assertEquals(listOf("b"), saved.alwaysAllow)
        }

    @Test
    fun exceptionsController_rollsBackOnFailureAndRejectsInvalidLocally() =
        runTest {
            val existing = PrivacyExceptionList(PrivacyExceptionRule.GroupInvite, alwaysAllow = listOf("a"))
            val repository =
                object : PrivacyExceptionsRepository {
                    var fail = false
                    var calls = 0

                    override suspend fun fetch(rule: PrivacyExceptionRule?) = mapOf(PrivacyExceptionRule.GroupInvite to existing)

                    override suspend fun replace(list: PrivacyExceptionList): PrivacyExceptionList {
                        calls++
                        if (fail) throw NetworkFailure(statusCode = 400, message = "bad", code = 42201)
                        return list
                    }
                }
            val controller = V4PrivacyExceptionsController(repository) { "me" }
            controller.load()
            assertTrue(controller.state.value.loaded)
            assertFalse(controller.save(existing.adding(listOf("me"), allow = false)))
            assertEquals(0, repository.calls)
            assertTrue(controller.state.value.notice!!.isNotBlank())
            controller.clearNotice()

            repository.fail = true
            assertFalse(controller.save(existing.adding(listOf("b"), allow = true)))
            assertEquals(existing, controller.state.value.list(PrivacyExceptionRule.GroupInvite))
            assertEquals("保存失败：名单里有无效或已注销的账号", controller.state.value.notice)

            repository.fail = false
            assertTrue(controller.save(existing.adding(listOf("b"), allow = false)))
            assertEquals(listOf("b"), controller.state.value.list(PrivacyExceptionRule.GroupInvite).neverAllow)
        }
}
