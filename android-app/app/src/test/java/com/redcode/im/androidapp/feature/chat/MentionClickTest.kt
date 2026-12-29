package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import com.redcode.im.androidapp.core.model.RoomMember
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 024 T013 / FR-009：气泡里 `@名字` 与被 @ 成员的对应，及可点击区间的生成。 */
class MentionClickTest {
    private val alice = RoomMember("u1", "alice", nickname = "Alice")
    private val bob = RoomMember("u2", "bob_99", nickname = "小鲍")
    private val restricted = RoomMember("u3", "", nickname = "Rita") // 受限成员：账号为空
    private val members = listOf(alice, bob, restricted)

    private fun spans(text: String, ids: List<String>, list: List<RoomMember> = members) = MentionMembers.resolveSpans(text, ids, list)

    private fun List<MentionMembers.MentionSpan>.pairs(text: String) = map { text.substring(it.range.first, it.range.last + 1) to it.userId }

    @Test
    fun matchesByUsernameOrNickname_caseInsensitive() {
        val text = "hola @ALICE y @bob_99 y @小鲍"
        assertEquals(
            listOf("@ALICE" to "u1", "@bob_99" to "u2", "@小鲍" to "u2"),
            spans(text, listOf("u1", "u2")).pairs(text),
        )
    }

    @Test
    fun restrictedMemberWithoutAccount_matchesByNicknameOnly() {
        val text = "@Rita @rita"
        assertEquals(listOf("@Rita" to "u3", "@rita" to "u3"), spans(text, listOf("u3")).pairs(text))
        // 账号为空不会把空 token 当成匹配。
        assertTrue(spans("@ 你好", listOf("u3")).isEmpty())
    }

    @Test
    fun onlyMembersInMentionedUserIdsAreClickable() {
        val text = "@alice @bob_99"
        // 名单里只有 bob：@alice 即使是群成员也不可点（不是这条消息被 @ 的人）。
        assertEquals(listOf("@bob_99" to "u2"), spans(text, listOf("u2")).pairs(text))
        assertTrue("旧服务端 / 没落库：没有名单就没有可点区间", spans(text, emptyList()).isEmpty())
    }

    @Test
    fun mentionAllLeftMemberAndUnknownNameAreNoOps() {
        // @所有人 / @all 不对应成员；已退群成员不在成员列表里；陌生名字对应不到。
        val text = "@all @所有人 @ghost @alice"
        assertEquals(listOf("@alice" to "u1"), spans(text, listOf("u1", "u-left")).pairs(text))
        assertTrue(spans("@ghost", listOf("u-left")).isEmpty())
        assertTrue(spans("@alice", listOf("u1"), emptyList()).isEmpty())
    }

    @Test
    fun ambiguousNameWithTwoMentionedMembers_isNotClickable() {
        val twin = RoomMember("u9", "alice2", nickname = "Alice")
        val text = "@Alice"
        assertTrue(spans(text, listOf("u1", "u9"), listOf(alice, twin)).isEmpty())
        // 只被 @ 了其中一个时仍能确定。
        assertEquals(listOf("@Alice" to "u9"), spans(text, listOf("u9"), listOf(alice, twin)).pairs(text))
    }

    @Test
    fun emailShapeIsNotAMention() {
        assertTrue(spans("write me@alice.com", listOf("u1")).isEmpty())
    }

    @Test
    fun richText_addsClickableLinkOnlyForResolvedMentions_andInvokesCallback() {
        val text = "@alice mira @ghost"
        val resolved = spans(text, listOf("u1"))
        val clicked = mutableListOf<String>()
        val styled =
            buildMessageRichText(
                text = text,
                mentionHighlightColor = Color.Red,
                mentionEnabled = true,
                entities = emptyList(),
                linkColor = Color.Blue,
                onEntityClick = null,
                mentionSpans = resolved,
                onMentionClick = { clicked += it },
            )
        val links = styled.getLinkAnnotations(0, text.length)
        assertEquals(1, links.size)
        assertEquals(0, links.single().start)
        assertEquals("@alice".length, links.single().end)
        (links.single().item as androidx.compose.ui.text.LinkAnnotation.Clickable).linkInteractionListener!!.onClick(links.single().item)
        assertEquals(listOf("u1"), clicked)
    }

    @Test
    fun richText_mentionOverlappingEntityYieldsToEntity_andNoCallbackMeansNoLinks() {
        val text = "@alice"
        val resolved = spans(text, listOf("u1"))
        val withoutCallback =
            buildMessageRichText(text, Color.Red, true, emptyList(), Color.Blue, onEntityClick = null, mentionSpans = resolved, onMentionClick = null)
        assertTrue(withoutCallback.getLinkAnnotations(0, text.length).isEmpty())
        val entity = TextEntity(TextEntityType.Url, 0, text.length, text)
        val overlapped =
            buildMessageRichText(text, Color.Red, true, listOf(entity), Color.Blue, onEntityClick = {}, mentionSpans = resolved, onMentionClick = {})
        assertEquals(listOf("url:0"), overlapped.getLinkAnnotations(0, text.length).map { (it.item as androidx.compose.ui.text.LinkAnnotation.Clickable).tag })
    }
}
