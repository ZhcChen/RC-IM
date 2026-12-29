package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import com.redcode.im.androidapp.core.model.ChatRoomType
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MentionAllTest {
    @Test
    fun recognizesAllTokens() {
        listOf("@所有人", "@All", "@everyone", "@here", "@全体成员", "@全体", "@全员", "@全体人员", "@ALL", "hi @Everyone!")
            .forEach { assertTrue(it, containsMentionAll(it)) }
    }

    @Test
    fun rejectsNonMentions() {
        listOf("@alice", "@所有人们", "@allx", "a@all.com", "me@here.org", "x_@all", "foo.@all", "+@all", "-@all", "@", "all", "@ 所有人")
            .forEach { assertFalse(it, containsMentionAll(it)) }
        assertFalse(containsMentionAll(null))
        assertFalse(containsMentionAll(""))
    }

    @Test
    fun allowsPrecedingNonAsciiAndPunctuation() {
        assertTrue(containsMentionAll("前面@所有人"))
        assertTrue(containsMentionAll("(@all)"))
        assertTrue(containsMentionAll("大家好，@所有人，开会"))
    }

    @Test
    fun rangesCoverMixedMentions() {
        val text = "@alice 和 @所有人 联系 a@all.com 以及 @here"
        val ranges = mentionAllRanges(text)
        assertEquals(listOf("@所有人", "@here"), ranges.map { text.substring(it.first, it.last + 1) })
    }

    @Test
    fun highlightKeepsTextUnchanged() {
        val text = "请 @所有人 注意"
        val styled = buildMentionAllHighlightedText(text, Color.Red)
        assertEquals(text, styled.text)
        assertEquals(1, styled.spanStyles.size)
        assertEquals(2, styled.spanStyles.single().start)
        assertEquals(6, styled.spanStyles.single().end)
        assertTrue(buildMentionAllHighlightedText(text, Color.Red, enabled = false).spanStyles.isEmpty())
        assertTrue(buildMentionAllHighlightedText("普通消息", Color.Red).spanStyles.isEmpty())
    }

    @Test
    fun suggestionRangeAtWordStart() {
        assertEquals(0 until 1, MentionAll.suggestionRange("@", 1))
        assertEquals(3 until 6, MentionAll.suggestionRange("hi @al", 6))
        assertEquals(0 until 3, MentionAll.suggestionRange("@所有", 3))
        assertEquals(2 until 4, MentionAll.suggestionRange("好，@所", 4))
        assertNull(MentionAll.suggestionRange("a@b", 3))
        assertNull(MentionAll.suggestionRange("user@exa", 8))
        assertNull(MentionAll.suggestionRange("hello", 5))
        assertNull(MentionAll.suggestionRange("@abc def", 8))
        assertNull(MentionAll.suggestionRange("x", 5))
    }

    @Test
    fun insertTextByLanguage() {
        assertEquals("@所有人", MentionAll.insertText(true))
        assertEquals("@all", MentionAll.insertText(false))
    }

    @Test
    fun permissionAndListTag() {
        assertTrue(canMentionAll(GroupMemberRole.Owner, ChatRoomType.Group))
        assertTrue(canMentionAll(GroupMemberRole.Admin, ChatRoomType.Group))
        assertFalse(canMentionAll(GroupMemberRole.Member, ChatRoomType.Group))
        assertFalse(canMentionAll(GroupMemberRole.Owner, ChatRoomType.Direct))
        assertTrue(shouldShowMentionAllTag(ChatRoomType.Group, 2, "@所有人 开会"))
        assertFalse(shouldShowMentionAllTag(ChatRoomType.Group, 0, "@所有人 开会"))
        assertFalse(shouldShowMentionAllTag(ChatRoomType.Direct, 2, "@所有人 开会"))
        assertFalse(shouldShowMentionAllTag(ChatRoomType.Group, 2, "普通"))
    }
}
