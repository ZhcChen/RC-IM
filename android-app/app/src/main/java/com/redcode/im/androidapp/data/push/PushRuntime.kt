package com.redcode.im.androidapp.data.push

import android.content.Context
import android.util.Log
import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.feature.notifications.AndroidNotificationDispatcher
import com.redcode.im.androidapp.network.APIClient

/** 进程级推送组件：由 Application 持有，界面层与 FirebaseMessagingService 共用同一份状态与登记锁。 */
class PushRuntime(context: Context) {
    private val appContext = context.applicationContext

    val store: PushStateStore = SharedPreferencesPushStateStore(appContext)

    val dispatcher = AndroidNotificationDispatcher(appContext)

    val registrar: PushTokenRegistrar =
        PushTokenRegistrar(
            api =
                HttpPushDeviceApi(
                    APIClient(
                        RedCodeEnvironment(
                            apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                            wsUrl = BuildConfig.REDCODE_WS_URL,
                        ),
                    ),
                ),
            tokenProvider = FirebasePushTokenProvider(appContext),
            store = store,
            log = { message, error -> runCatching { Log.w("RedCodePush", message, error) } },
        )
}
