package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.RoomMember
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class GroupMemberDisplayTest {
    private fun member(userId: String = "u-1", username: String = "alvaro", nickname: String? = "Alvaro") =
        RoomMember(userId = userId, username = username, nickname = nickname)

    @Test
    fun remarkWinsAndShowsNicknameAndAccount() {
        val label = groupMemberLabel(member(), remark = "客户A")
        assertEquals("客户A", label.primary)
        assertEquals("Alvaro · @alvaro", label.secondary)
    }

    @Test
    fun remarkWithBlankNicknameShowsOnlyAccount() {
        val label = groupMemberLabel(member(nickname = "  "), remark = " 客户A ")
        assertEquals("客户A", label.primary)
        assertEquals("@alvaro", label.secondary)
    }

    @Test
    fun remarkSameAsNicknameShowsOnlyAccount() {
        val label = groupMemberLabel(member(nickname = "Alvaro"), remark = "Alvaro")
        assertEquals("Alvaro", label.primary)
        assertEquals("@alvaro", label.secondary)
    }

    @Test
    fun remarkSameAsAccountWithoutNicknameHasNoSecondLine() {
        val label = groupMemberLabel(member(nickname = null), remark = "alvaro")
        assertEquals("alvaro", label.primary)
        assertNull(label.secondary)
    }

    @Test
    fun noRemarkUsesNicknameAndAccountDistinguishesCase() {
        val upper = groupMemberLabel(member(userId = "u-1", username = "alvaro1", nickname = "Alvaro"), remark = null)
        val lower = groupMemberLabel(member(userId = "u-2", username = "alvaro2", nickname = "alvaro"), remark = "")
        assertEquals("Alvaro", upper.primary)
        assertEquals("@alvaro1", upper.secondary)
        assertEquals("alvaro", lower.primary)
        assertEquals("@alvaro2", lower.secondary)
    }

    @Test
    fun nicknameBlankFallsBackToAccountWithoutSecondLine() {
        val label = groupMemberLabel(member(nickname = ""), remark = null)
        assertEquals("alvaro", label.primary)
        assertNull(label.secondary)
    }

    @Test
    fun nicknameEqualToAccountHasNoSecondLine() {
        assertNull(groupMemberLabel(member(nickname = "alvaro"), remark = null).secondary)
    }

    @Test
    fun blankAccountFallsBackToUserId() {
        val label = groupMemberLabel(member(userId = "u-9", username = " ", nickname = null), remark = null)
        assertEquals("u-9", label.primary)
        assertNull(label.secondary)
    }

    @Test
    fun searchMatchesRemarkNicknameAccountAndUserIdIgnoringCaseAndSpaces() {
        val target = member(userId = "uid-777", username = "alvaro_bcn", nickname = "Alvaro")
        assertTrue(groupMemberMatches(target, "VIP 客户", "  vip "))
        assertTrue(groupMemberMatches(target, null, "ALVARO"))
        assertTrue(groupMemberMatches(target, null, " _BCN "))
        assertTrue(groupMemberMatches(target, null, "uid-7"))
        assertTrue(groupMemberMatches(target, null, "   "))
        assertFalse(groupMemberMatches(target, null, "vip"))
        assertFalse(groupMemberMatches(target, "VIP", "maria"))
    }

    @Test
    fun uiStateBuildsRemarkMapAndDegradesWithoutContacts() {
        val m = member()
        val withFriends =
            GroupManagementUiState(
                members = listOf(m),
                contacts =
                    listOf(
                        Contact(userId = "u-1", accountName = "alvaro", displayName = "Alvaro", remark = "客户A"),
                        Contact(userId = "u-2", accountName = "x", displayName = "X", remark = "  "),
                    ),
            )
        assertEquals(mapOf("u-1" to "客户A"), withFriends.memberRemarks)
        assertEquals("客户A", withFriends.memberLabel(m).primary)
        assertTrue(withFriends.memberMatches(m, "客户"))

        val noFriends = GroupManagementUiState(members = listOf(m))
        assertEquals(GroupMemberLabel("Alvaro", "@alvaro"), noFriends.memberLabel(m))
        assertFalse(noFriends.memberMatches(m, "客户"))
    }

    @Test
    fun subtitleJoinsSecondaryAndRole() {
        assertEquals("@alvaro · Owner", groupMemberSubtitle(GroupMemberLabel("A", "@alvaro"), "Owner"))
        assertEquals("Owner", groupMemberSubtitle(GroupMemberLabel("A"), "Owner"))
        assertEquals("@alvaro", groupMemberSubtitle(GroupMemberLabel("A", "@alvaro"), null))
        assertNull(groupMemberSubtitle(GroupMemberLabel("A"), null))
    }

    private fun contact(userId: String, remark: String?) =
        Contact(userId = userId, accountName = "acc-$userId", displayName = "dn-$userId", remark = remark)

    @Test
    fun mergeMemberRemarks_usesServerRemarkWhenNotInContacts() {
        val members = listOf(member("u-1").copy(friendRemark = " 老王 "), member("u-2"))
        val merged = mergeMemberRemarks(emptyList(), members)
        assertEquals(mapOf("u-1" to "老王"), merged)
    }

    @Test
    fun mergeMemberRemarks_localContactWinsAndClearedRemarkDoesNotResurrect() {
        val members =
            listOf(
                member("u-1").copy(friendRemark = "旧备注"),
                member("u-2").copy(friendRemark = "服务端备注"),
                member("u-3").copy(friendRemark = "   "),
            )
        val contacts = listOf(contact("u-1", "新备注"), contact("u-2", null))
        val merged = mergeMemberRemarks(contacts, members)
        assertEquals("新备注", merged["u-1"])
        assertNull(merged["u-2"])
        assertNull(merged["u-3"])
    }

    @Test
    fun groupMemberContactName_fallsBackToServerRemarkWithoutFriend() {
        val m = member().copy(friendRemark = "客户B")
        assertEquals("客户B", groupMemberContactName(m, null))
        assertEquals("本地备注", groupMemberContactName(m, contact("u-1", "本地备注")))
        assertEquals("Alvaro", groupMemberContactName(m, contact("u-1", null)))
    }
}
