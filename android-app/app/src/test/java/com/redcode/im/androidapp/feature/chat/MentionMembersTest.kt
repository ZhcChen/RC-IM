package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.RoomMember
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MentionMembersTest {
    private val me = RoomMember("me", "myname", nickname = "Me Myself")
    private val alice = RoomMember("u1", "alice", nickname = "Alice Wang")
    private val bob = RoomMember("u2", "bob_99", nickname = "小鲍")
    private val carol = RoomMember("u3", "carol", nickname = null)
    private val members = listOf(me, alice, bob, carol)

    private fun names(list: List<MentionCandidate>) = list.map { it.userId }

    @Test
    fun filtersByNicknameOrUsernameCaseInsensitive() {
        assertEquals(listOf("u1"), names(MentionMembers.candidates(ChatRoomType.Group, members, "me", "WANG")))
        assertEquals(listOf("u1"), names(MentionMembers.candidates(ChatRoomType.Group, members, "me", "alic")))
        assertEquals(listOf("u2"), names(MentionMembers.candidates(ChatRoomType.Group, members, "me", "小")))
        assertEquals(listOf("u2"), names(MentionMembers.candidates(ChatRoomType.Group, members, "me", "bob_9")))
        assertTrue(MentionMembers.candidates(ChatRoomType.Group, members, "me", "zzz").isEmpty())
    }

    @Test
    fun emptyQueryListsEveryoneExceptSelfInMemberOrder() {
        assertEquals(listOf("u1", "u2", "u3"), names(MentionMembers.candidates(ChatRoomType.Group, members, "me", "")))
    }

    @Test
    fun prefixMatchesComeBeforeContainsMatches() {
        val list = listOf(
            RoomMember("a", "xxcarl"),
            RoomMember("b", "carlos"),
            RoomMember("c", "zed", nickname = "Carl"),
        )
        assertEquals(listOf("b", "c", "a"), names(MentionMembers.candidates(ChatRoomType.Group, list, "me", "carl")))
    }

    @Test
    fun directAndFavoriteChatsNeverProduceCandidates() {
        assertTrue(MentionMembers.candidates(ChatRoomType.Direct, members, "me", "").isEmpty())
        assertTrue(MentionMembers.candidates(ChatRoomType.Favorite, members, "me", "a").isEmpty())
    }

    @Test
    fun candidateCountIsCapped() {
        val big = (1..500).map { RoomMember("id$it", "user$it") }
        assertEquals(MentionMembers.MAX_CANDIDATES, MentionMembers.candidates(ChatRoomType.Group, big, "me", "").size)
        assertEquals(MentionMembers.MAX_CANDIDATES, MentionMembers.candidates(ChatRoomType.Group, big, "me", "user").size)
        assertEquals(5, MentionMembers.candidates(ChatRoomType.Group, big, "me", "user", limit = 5).size)
    }

    @Test
    fun insertsUsernameWithTrailingSpaceNotNickname() {
        val candidate = MentionMembers.candidates(ChatRoomType.Group, members, "me", "wang").single()
        assertEquals("alice", candidate.token)
        assertEquals("@alice ", MentionMembers.insertionText(candidate))
    }

    @Test
    fun insertionReplacesTypedFragmentAndPlacesCursorAfterSpace() {
        val candidate = MentionCandidate(alice, "alice")
        val text = "hi @al"
        val range = MentionMembers.queryAt(text, text.length)!!.range
        val result = MentionMembers.insert(text, range, candidate)
        assertEquals("hi @alice ", result.text)
        assertEquals(10, result.cursor)
        // 光标在中间时保留后文。
        val mid = "@a 你好"
        val midRange = MentionMembers.queryAt(mid, 2)!!.range
        val midResult = MentionMembers.insert(mid, midRange, candidate)
        assertEquals("@alice  你好", midResult.text)
        assertEquals(7, midResult.cursor)
    }

    @Test
    fun queryAtOnlyInsideWordStartMention() {
        assertEquals("al", MentionMembers.queryAt("hi @al", 6)?.query)
        assertEquals("", MentionMembers.queryAt("@", 1)?.query)
        assertNull(MentionMembers.queryAt("mail a@b", 8))
        assertNull(MentionMembers.queryAt("hello", 5))
        assertNull(MentionMembers.queryAt("@abc def", 8))
    }

    @Test
    fun insertedTokenIsRecognizedByServerScanRules() {
        // 插入的 `@alice ` 必须被服务端规则整体切出（按本端与服务端一致的扫描实现）。
        val candidate = MentionCandidate(bob, "bob_99")
        val text = MentionMembers.insert("@b", 0..1, candidate).text
        val matched = MentionAll.ranges(text, extraTokens = setOf("bob_99")).map { text.substring(it.first, it.last + 1) }
        assertEquals(listOf("@bob_99"), matched)
    }

    @Test
    fun usernameUnusableFallsBackToSingleWordNicknameOrSkipsMember() {
        val restricted = RoomMember("r1", "", nickname = "Rita")
        val masked = RoomMember("r2", "138****0000", nickname = "Rick")
        val spaced = RoomMember("r3", "", nickname = "Has Space")
        val dotted = RoomMember("r4", "john.doe", nickname = null)
        assertEquals("Rita", MentionMembers.tokenOf(restricted))
        assertEquals("Rick", MentionMembers.tokenOf(masked))
        assertNull(MentionMembers.tokenOf(spaced))
        assertNull(MentionMembers.tokenOf(dotted))
        val list = MentionMembers.candidates(ChatRoomType.Group, listOf(restricted, masked, spaced, dotted), "me", "")
        assertEquals(listOf("r1", "r2"), names(list))
    }

    @Test
    fun allRowVisibilityFollowsPermissionAndQuery() {
        assertTrue(mentionAllRowVisible(true, ""))
        assertTrue(mentionAllRowVisible(true, "al"))
        assertTrue(mentionAllRowVisible(true, "所"))
        assertFalse(mentionAllRowVisible(true, "bob"))
        assertFalse(mentionAllRowVisible(false, ""))
        assertFalse(mentionAllRowVisible(false, "all"))
    }

    @Test
    fun selfTokensCollectUsernameAndNicknameOnlyWhenRecognizable() {
        // 昵称含空格服务端识别不了，不进集合；服务端只按成员 username / nickname 匹配，所以不含显示名。
        assertEquals(setOf("myname"), MentionMembers.selfTokens(members, "me"))
        val single = listOf(RoomMember("me", "Me.Dot", nickname = "Solo"))
        assertEquals(setOf("solo"), MentionMembers.selfTokens(single, "me"))
        assertTrue(MentionMembers.selfTokens(emptyList(), "me").isEmpty())
    }

    @Test
    fun devanagariTokenSplitsAtViramaLikeServer() {
        // Rust is_alphanumeric：天城文元音符号（Other_Alphabetic）算字符，virama U+094D 不算，服务端在 virama 处切断。
        val text = "@नमस्ते"
        val ranges = MentionAll.ranges(text, extraTokens = setOf("नमस"))
        assertEquals(listOf("@नमस"), ranges.map { text.substring(it.first, it.last + 1) })
        // 含元音符号 / 数字符号但没有 virama 的昵称整体可识别。
        assertTrue(MentionMembers.isMentionToken("हिंदी"))
        assertTrue(MentionMembers.isMentionToken("कमल"))
        assertTrue(MentionMembers.isMentionToken("तेज१२"))
        val whole = "@हिंदी hi"
        assertEquals(listOf("@हिंदी"), MentionAll.ranges(whole, setOf("हिंदी")).map { whole.substring(it.first, it.last + 1) })
        // 带 virama 的昵称服务端永远匹配不到整串，不进候选 token。
        assertFalse(MentionMembers.isMentionToken("नमस्ते"))
    }

    @Test
    fun combiningMarkNicknamesEnterCandidatesAndNumbersCount() {
        val hindi = RoomMember("h1", "", nickname = "हिंदी")
        val virama = RoomMember("h2", "", nickname = "नमस्ते")
        val roman = RoomMember("h3", "", nickname = "Ⅻ½")
        val list = MentionMembers.candidates(ChatRoomType.Group, listOf(hindi, virama, roman), "me", "")
        assertEquals(listOf("h1", "h3"), list.map { it.userId })
        assertEquals("हिंदी", list.first().token)
    }

    @Test
    fun usernameWithDotUppercaseOrChineseFollowsServerRules() {
        // 含点：服务端在 `.` 处切断，用户名整串匹配不到，退回昵称。
        assertEquals("Jdoe", MentionMembers.tokenOf(RoomMember("a", "john.doe", nickname = "Jdoe")))
        assertNull(MentionMembers.tokenOf(RoomMember("a", "john.doe")))
        // 大写：服务端比较前转小写，保留原样插入，匹配时小写化。
        val upper = RoomMember("b", "Alice_X")
        assertEquals("Alice_X", MentionMembers.tokenOf(upper))
        assertEquals("alice_x", MentionMembers.normalize("Alice_X"))
        val text = "@Alice_X"
        assertEquals(1, MentionAll.ranges(text, setOf("alice_x")).size)
        // 中文：字母数字，整串可识别。
        assertEquals("小明", MentionMembers.tokenOf(RoomMember("c", "小明")))
    }

    @Test
    fun highlightsMentionsOfSelfAndAllButNotOthers() {
        val text = "@Myname 和 @alice 还有 @所有人"
        val styled = buildMentionAllHighlightedText(text, Color.Red, selfTokens = setOf("myname"))
        assertEquals(text, styled.text)
        val spans = styled.spanStyles.map { text.substring(it.start, it.end) }
        assertEquals(listOf("@Myname", "@所有人"), spans)
        // 没有本人 token 时，@到别人与本人都不高亮。
        assertEquals(listOf("@所有人"), buildMentionAllHighlightedText(text, Color.Red).spanStyles.map { text.substring(it.start, it.end) })
    }

    @Test
    fun selfMentionDoesNotMatchEmailOrLongerWord() {
        val styled = buildMentionAllHighlightedText("mail me@myname.com, @mynameX 以及 x_@myname", Color.Red, selfTokens = setOf("myname"))
        assertTrue(styled.spanStyles.isEmpty())
    }

    @Test
    fun highlightDisabledOutsideGroups() {
        val styled = buildMentionAllHighlightedText("@myname", Color.Red, enabled = false, selfTokens = setOf("myname"))
        assertTrue(styled.spanStyles.isEmpty())
    }
}
