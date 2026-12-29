package com.redcode.im.androidapp.data.push

import android.content.Context
import java.util.UUID

/** 已向服务端登记成功的记录：同一用户 + 同一令牌即视为已注册。 */
data class PushRegistration(
    val userId: String,
    val deviceToken: String,
    val registeredAtMillis: Long,
)

/** 推送本地状态：稳定的设备标识、最近一次登记、用户是否开启通知（供无界面的 Service 使用）。 */
interface PushStateStore {
    fun deviceId(): String

    fun registration(): PushRegistration?

    fun saveRegistration(registration: PushRegistration)

    fun clearRegistration()

    var notificationsEnabled: Boolean
}

class InMemoryPushStateStore(
    private val idFactory: () -> String = { "android-" + UUID.randomUUID() },
) : PushStateStore {
    private var id: String? = null
    private var current: PushRegistration? = null
    override var notificationsEnabled: Boolean = true

    override fun deviceId(): String = id ?: idFactory().also { id = it }

    override fun registration(): PushRegistration? = current

    override fun saveRegistration(registration: PushRegistration) {
        current = registration
    }

    override fun clearRegistration() {
        current = null
    }
}

class SharedPreferencesPushStateStore(
    context: Context,
) : PushStateStore {
    private val prefs = context.applicationContext.getSharedPreferences(FILE, Context.MODE_PRIVATE)

    @Synchronized
    override fun deviceId(): String {
        prefs.getString(KEY_DEVICE_ID, null)?.takeIf { it.isNotBlank() }?.let { return it }
        return ("android-" + UUID.randomUUID()).also { prefs.edit().putString(KEY_DEVICE_ID, it).apply() }
    }

    override fun registration(): PushRegistration? {
        val userId = prefs.getString(KEY_USER_ID, null) ?: return null
        val token = prefs.getString(KEY_TOKEN, null) ?: return null
        return PushRegistration(userId, token, prefs.getLong(KEY_REGISTERED_AT, 0L))
    }

    override fun saveRegistration(registration: PushRegistration) {
        prefs.edit()
            .putString(KEY_USER_ID, registration.userId)
            .putString(KEY_TOKEN, registration.deviceToken)
            .putLong(KEY_REGISTERED_AT, registration.registeredAtMillis)
            .apply()
    }

    override fun clearRegistration() {
        prefs.edit().remove(KEY_USER_ID).remove(KEY_TOKEN).remove(KEY_REGISTERED_AT).apply()
    }

    override var notificationsEnabled: Boolean
        get() = prefs.getBoolean(KEY_ENABLED, true)
        set(value) {
            prefs.edit().putBoolean(KEY_ENABLED, value).apply()
        }

    private companion object {
        const val FILE = "redcode_push_state"
        const val KEY_DEVICE_ID = "device_id"
        const val KEY_USER_ID = "registered_user_id"
        const val KEY_TOKEN = "registered_token"
        const val KEY_REGISTERED_AT = "registered_at"
        const val KEY_ENABLED = "notifications_enabled"
    }
}
