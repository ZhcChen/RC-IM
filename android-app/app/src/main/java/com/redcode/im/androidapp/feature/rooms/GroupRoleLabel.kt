package com.redcode.im.androidapp.feature.rooms

internal fun groupRoleLabel(role: String, owner: String, admin: String, member: String): String = when (role) {
    "owner" -> owner
    "admin" -> admin
    "member" -> member
    else -> role
}
