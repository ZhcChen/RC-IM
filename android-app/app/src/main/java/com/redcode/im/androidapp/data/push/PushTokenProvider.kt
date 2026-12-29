package com.redcode.im.androidapp.data.push

import android.content.Context
import com.google.android.gms.tasks.Task
import com.google.firebase.FirebaseApp
import com.google.firebase.messaging.FirebaseMessaging
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException
import kotlinx.coroutines.suspendCancellableCoroutine

/** FCM 令牌来源的抽象，便于在 JVM 单测里替换。 */
interface PushTokenProvider {
    /** 当前构建是否带有推送配置（没有 google-services.json 时为 false，所有推送动作应跳过）。 */
    val isAvailable: Boolean

    /** 取当前 FCM 令牌；不可用或取不到时返回 null。 */
    suspend fun fetchToken(): String?

    /** 作废本机 FCM 令牌（退出登录时调用）。 */
    suspend fun deleteToken()
}

class FirebasePushTokenProvider(
    private val context: Context,
) : PushTokenProvider {
    override val isAvailable: Boolean
        get() = runCatching { FirebaseApp.getApps(context).isNotEmpty() }.getOrDefault(false)

    override suspend fun fetchToken(): String? {
        if (!isAvailable) return null
        return FirebaseMessaging.getInstance().token.await()?.takeIf { it.isNotBlank() }
    }

    override suspend fun deleteToken() {
        if (!isAvailable) return
        FirebaseMessaging.getInstance().deleteToken().await()
    }
}

private suspend fun <T> Task<T>.await(): T? =
    suspendCancellableCoroutine { continuation ->
        addOnCompleteListener { task ->
            if (!continuation.isActive) return@addOnCompleteListener
            if (task.isSuccessful) {
                continuation.resume(task.result)
            } else {
                continuation.resumeWithException(task.exception ?: IllegalStateException("Firebase 任务失败"))
            }
        }
    }
