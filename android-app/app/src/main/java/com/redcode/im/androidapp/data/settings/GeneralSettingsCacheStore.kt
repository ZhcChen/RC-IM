package com.redcode.im.androidapp.data.settings

import android.content.Context

/**
 * 客户端可见全局设置（`GET /settings/general`）的本地“最后已知值”。
 *
 * 只持久化需要在冷启动、网络返回前就生效的开关；读取同步完成，便于仓库构造时直接作为初始值。
 */
interface GeneralSettingsCacheStore {
    /** 最后一次确认的“允许撤回好友申请”；从未记录过时返回 null。 */
    fun loadFriendRequestWithdrawEnabled(): Boolean?

    fun saveFriendRequestWithdrawEnabled(enabled: Boolean)

    /** 最后一次确认的「群成员资料仅群主/管理员可见」；从未记录过时返回 null。 */
    fun loadGroupMemberProfileAdminOnly(): Boolean? = null

    fun saveGroupMemberProfileAdminOnly(enabled: Boolean) {}
}

class InMemoryGeneralSettingsCacheStore(
    private var friendRequestWithdrawEnabled: Boolean? = null,
    private var groupMemberProfileAdminOnly: Boolean? = null,
) : GeneralSettingsCacheStore {
    override fun loadFriendRequestWithdrawEnabled(): Boolean? = friendRequestWithdrawEnabled

    override fun saveFriendRequestWithdrawEnabled(enabled: Boolean) {
        friendRequestWithdrawEnabled = enabled
    }

    override fun loadGroupMemberProfileAdminOnly(): Boolean? = groupMemberProfileAdminOnly

    override fun saveGroupMemberProfileAdminOnly(enabled: Boolean) {
        groupMemberProfileAdminOnly = enabled
    }
}

class SharedPreferencesGeneralSettingsCacheStore(
    context: Context,
) : GeneralSettingsCacheStore {
    private val prefs = context.applicationContext.getSharedPreferences(FILE, Context.MODE_PRIVATE)

    override fun loadFriendRequestWithdrawEnabled(): Boolean? =
        if (prefs.contains(KEY_FRIEND_REQUEST_WITHDRAW_ENABLED)) {
            prefs.getBoolean(KEY_FRIEND_REQUEST_WITHDRAW_ENABLED, true)
        } else {
            null
        }

    override fun saveFriendRequestWithdrawEnabled(enabled: Boolean) {
        prefs.edit().putBoolean(KEY_FRIEND_REQUEST_WITHDRAW_ENABLED, enabled).apply()
    }

    override fun loadGroupMemberProfileAdminOnly(): Boolean? =
        if (prefs.contains(KEY_GROUP_MEMBER_PROFILE_ADMIN_ONLY)) {
            prefs.getBoolean(KEY_GROUP_MEMBER_PROFILE_ADMIN_ONLY, false)
        } else {
            null
        }

    override fun saveGroupMemberProfileAdminOnly(enabled: Boolean) {
        prefs.edit().putBoolean(KEY_GROUP_MEMBER_PROFILE_ADMIN_ONLY, enabled).apply()
    }

    private companion object {
        const val FILE = "redcode_general_settings"
        const val KEY_FRIEND_REQUEST_WITHDRAW_ENABLED = "friend_request_withdraw_enabled"
        const val KEY_GROUP_MEMBER_PROFILE_ADMIN_ONLY = "group_member_profile_admin_only"
    }
}
