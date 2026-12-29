package com.redcode.im.androidapp.feature.rooms

import org.junit.Assert.assertEquals
import org.junit.Test

class GroupRoleLabelTest {
    @Test
    fun knownServerRoles_displayApplicationLanguage() {
        assertEquals("群主", label("owner"))
        assertEquals("群管理员", label("admin"))
        assertEquals("群成员", label("member"))
        assertEquals("Propriétaire", groupRoleLabel("owner", "Propriétaire", "Administrateurs", "Membres"))
    }

    @Test
    fun unrecognizedRole_isNotMisrepresentedAsKnownRole() {
        assertEquals("moderator", label("moderator"))
        assertEquals("", label(""))
    }

    private fun label(role: String) = groupRoleLabel(role, "群主", "群管理员", "群成员")
}
