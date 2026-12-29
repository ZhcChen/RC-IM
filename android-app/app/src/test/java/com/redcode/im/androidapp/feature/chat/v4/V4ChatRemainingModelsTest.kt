package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.EntitlementsJson
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.feature.chat.VoiceTranscriptionPhase
import java.time.Instant
import java.time.ZoneOffset
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4ChatRemainingModelsTest {
    private fun result(id: String, roomId: String, at: String = "2026-11-20T08:00:00Z") =
        GlobalMessageSearchResult(
            id = id,
            roomId = roomId,
            roomName = "Room $roomId",
            senderId = "u1",
            senderName = "Ana",
            content = "hola $id",
            messageType = "text",
            timestamp = Instant.parse(at),
        )

    // region 全局搜索

    // 全局搜索分段与主体状态见 GlobalSearchViewModelTest（011 T047）。

    @Test
    fun globalSearchChips_trimDedupeDropBlankAndLimitToFour() {
        assertEquals(listOf("a", "b", "c", "d"), v4GlobalSearchChips(listOf(" a ", "b", "a", "", "c", "d", "e")))
        assertTrue(v4GlobalSearchChips(emptyList()).isEmpty())
    }

    @Test
    fun searchSnippet_keepsShortPrefixAndCutsBeforeLateHit() {
        assertEquals("hola mundo", v4SearchSnippet("hola mundo", "mundo"))
        assertEquals("hola mundo", v4SearchSnippet("hola mundo", "  "))
        assertEquals("hola mundo", v4SearchSnippet("hola mundo", "xyz"))
        val long = "0123456789abcdefghijKLMNOPQRSTUVWXYZ"
        // 命中位置 20 > 18：从命中前 12 个字符截起并加“…”，忽略大小写。
        assertEquals("…" + long.substring(8), v4SearchSnippet(long, "klm"))
        // 命中位置正好 18 时不截。
        assertEquals(long, v4SearchSnippet(long, "ij"))
    }

    @Test
    fun globalSearchGroups_keepRoomOrderAndResultOrder() {
        val groups = v4GlobalSearchGroups(listOf(result("m1", "r1"), result("m2", "r2"), result("m3", "r1")))
        assertEquals(listOf("r1", "r2"), groups.map { it.roomId })
        assertEquals(listOf("m1", "m3"), groups.first().results.map { it.id })
    }

    @Test
    fun globalSearchTime_todayYearAndOlder() {
        val now = Instant.parse("2026-11-20T12:00:00Z")
        assertEquals("08:05", v4GlobalSearchTime(Instant.parse("2026-11-20T08:05:00Z"), now, ZoneOffset.UTC))
        assertEquals("03-02", v4GlobalSearchTime(Instant.parse("2026-03-02T08:05:00Z"), now, ZoneOffset.UTC))
        assertEquals("2025-12-31", v4GlobalSearchTime(Instant.parse("2025-12-31T23:00:00Z"), now, ZoneOffset.UTC))
    }

    // endregion

    // region 聊天信息

    @Test
    fun chatInfoSections_groupHasAnnouncementFirst() {
        val group = v4ChatInfoSections(ChatRoomType.Group)
        assertEquals(listOf(V4ChatInfoItem.Announcement), group.first())
        assertEquals(4, group.size)
        val direct = v4ChatInfoSections(ChatRoomType.Direct)
        assertEquals(
            listOf(
                listOf(V4ChatInfoItem.Muted, V4ChatInfoItem.Pinned),
                listOf(V4ChatInfoItem.Search, V4ChatInfoItem.Settings),
                listOf(V4ChatInfoItem.ClearHistory),
            ),
            direct,
        )
        assertFalse(V4ChatInfoItem.Announcement in v4ChatInfoSections(ChatRoomType.Favorite).flatten())
    }

    @Test
    fun chatInfoClear_requiresPermissionAndNotFavorite() {
        assertTrue(v4ChatInfoClearEnabled(canClearHistory = true, roomType = ChatRoomType.Direct))
        assertFalse(v4ChatInfoClearEnabled(canClearHistory = false, roomType = ChatRoomType.Direct))
        assertFalse(v4ChatInfoClearEnabled(canClearHistory = true, roomType = ChatRoomType.Favorite))
    }

    @Test
    fun chatInfoSubtitle_joinsAccountAndSignature() {
        assertEquals("@ana · hola", v4ChatInfoDirectSubtitle(" ana ", " hola "))
        assertEquals("@ana", v4ChatInfoDirectSubtitle("ana", " "))
        assertEquals("hola", v4ChatInfoDirectSubtitle(null, "hola"))
        assertNull(v4ChatInfoDirectSubtitle("", null))
    }

    @Test
    fun chatInfoContactState_loadingWinsOverFailed() {
        assertEquals(V4ChatInfoContactState.Loading, v4ChatInfoContactState(loading = true, failed = true))
        assertEquals(V4ChatInfoContactState.Failed, v4ChatInfoContactState(loading = false, failed = true))
        assertEquals(V4ChatInfoContactState.Hidden, v4ChatInfoContactState(loading = false, failed = false))
    }

    // endregion

    // region 投票

    @Test
    fun pollOptions_addUpToTwelveRemoveDownToTwo() {
        assertTrue(v4PollCanAddOption(11, saving = false))
        assertFalse(v4PollCanAddOption(12, saving = false))
        assertFalse(v4PollCanAddOption(3, saving = true))
        assertTrue(v4PollCanRemoveOption(3))
        assertFalse(v4PollCanRemoveOption(2))
    }

    @Test
    fun pollCreateError_invalidThenUncertainThenServerTextThenGeneric() {
        assertEquals(V4PollCreateError.Res(R.string.poll_invalid), v4PollCreateError(invalid = true, failed = true, uncertain = true, failureMessage = "x"))
        assertNull(v4PollCreateError(invalid = false, failed = false, uncertain = false, failureMessage = null))
        assertEquals(V4PollCreateError.Res(R.string.poll_uncertain), v4PollCreateError(invalid = false, failed = true, uncertain = true, failureMessage = "x"))
        assertEquals(V4PollCreateError.Text("busy"), v4PollCreateError(invalid = false, failed = true, uncertain = false, failureMessage = "busy"))
        assertEquals(V4PollCreateError.Res(R.string.poll_failed), v4PollCreateError(invalid = false, failed = true, uncertain = false, failureMessage = " "))
    }

    @Test
    fun attachPollState_unavailableShowsRetryAndDisablesCreate() {
        assertEquals(V4AttachPollState(createEnabled = true, showRetry = false), v4AttachPollState(available = true, editing = false, uploading = false))
        assertEquals(V4AttachPollState(createEnabled = false, showRetry = true), v4AttachPollState(available = false, editing = false, uploading = false))
        assertFalse(v4AttachPollState(available = true, editing = true, uploading = false).createEnabled)
        assertFalse(v4AttachPollState(available = true, editing = false, uploading = true).createEnabled)
    }

    // endregion

    // region 翻译

    @Test
    fun translationOptions_followSelectableOrderAndMarkSelection() {
        val options = v4TranslationLanguageOptions(TranslationLanguage.Es)
        assertEquals(TranslationLanguage.selectable, options.map { it.first })
        assertEquals(listOf(TranslationLanguage.Es), options.filter { it.second }.map { it.first })
        assertFalse(TranslationLanguage.Zh in options.map { it.first })
    }

    @Test
    fun translationTargetOptions_includeChineseOnlyWithTranslationZhEntitlement() {
        val entitled = EntitlementsJson.parse("""{"entitlements":{"i18n.translation_zh":true}}""")
        val revoked = EntitlementsJson.parse("""{"entitlements":{}}""")
        assertEquals(
            listOf(TranslationLanguage.Zh, TranslationLanguage.En, TranslationLanguage.Es),
            v4TranslationTargetOptions(TranslationLanguage.Es, entitled).map { it.first },
        )
        assertEquals(listOf(TranslationLanguage.Zh), v4TranslationTargetOptions(TranslationLanguage.Zh, entitled).filter { it.second }.map { it.first })
        assertEquals(TranslationLanguage.selectable, v4TranslationTargetOptions(TranslationLanguage.Es, Entitlements()).map { it.first })
        // 权益撤销（entitlements_update 带来新的空权益）后中文消失。
        assertEquals(TranslationLanguage.selectable, v4TranslationTargetOptions(TranslationLanguage.Es, revoked).map { it.first })
        assertFalse(TranslationLanguage.Zh in TranslationLanguage.targetOptions(Entitlements(translationZh = false)))
    }

    @Test
    fun translationPair_sameLanguageInvalidAndLabelsDistinct() {
        assertFalse(v4TranslationPairValid(TranslationLanguage.En, TranslationLanguage.En))
        assertTrue(v4TranslationPairValid(TranslationLanguage.Zh, TranslationLanguage.Es))
        assertEquals(3, TranslationLanguage.entries.map(::v4TranslationLanguageLabel).toSet().size)
    }

    // endregion

    // region 附件与发送

    @Test
    fun fileKindLabel_byExtensionOrMime() {
        assertEquals(R.string.g1_file_kind_archive, v4FileKindLabel("A.ZIP", null))
        assertEquals(R.string.g1_file_kind_archive, v4FileKindLabel("blob", "application/gzip"))
        assertEquals(R.string.g1_file_kind_word, v4FileKindLabel("cv.docx", null))
        assertEquals(R.string.g1_file_kind_ppt, v4FileKindLabel("deck", "application/vnd.ms-powerpoint"))
        assertEquals(R.string.g1_file_kind_excel, v4FileKindLabel("data.csv", null))
        assertEquals(R.string.g1_file_kind_unknown, v4FileKindLabel("notes.txt", "text/plain"))
    }

    @Test
    fun percentages_clampAndRound() {
        assertEquals(0, v4SendProgressPercent(-1f))
        assertEquals(50, v4SendProgressPercent(0.499f))
        assertEquals(100, v4SendProgressPercent(3f))
        assertEquals(115, v4FontScalePercent(1.15f))
        assertEquals(0, v4TranscriptionPercent(null))
        assertEquals(42, v4TranscriptionPercent(0.429f))
        assertEquals(100, v4TranscriptionPercent(2f))
    }

    @Test
    fun transcriptionPanel_mapsEveryPhase() {
        assertEquals(
            listOf(
                V4TranscriptionPanel.Hidden,
                V4TranscriptionPanel.Preparing,
                V4TranscriptionPanel.Transcribing,
                V4TranscriptionPanel.Result,
                V4TranscriptionPanel.Error,
            ),
            VoiceTranscriptionPhase.entries.map(::v4TranscriptionPanel),
        )
    }

    // endregion
}
