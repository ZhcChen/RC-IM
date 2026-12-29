package com.redcode.im.androidapp.feature.share

import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Process
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * 011 T050 系统“分享到 Chatly”带来的内容：文字（EXTRA_TEXT，带主题时拼在前面）与若干内容 Uri（图片、文件）。
 * Uri 的读取权限随启动本应用的 Intent 授予，只在本次 Activity 存活期间有效，所以确认后立即在会话里发送。
 */
data class SharePayload(
    val text: String?,
    val uris: List<Uri>,
    val mimeType: String?,
) {
    val isEmpty: Boolean get() = text.isNullOrBlank() && uris.isEmpty()

    companion object {
        /** 同一次分享最多带的附件数（与相册多选上限同量级，避免一次触发过多上传）。 */
        const val MAX_ITEMS = 10

        /**
         * 解析系统分享 Intent；附件 Uri 先经 [ShareUriPolicy] 过滤（只收外部应用的 `content://`），
         * 被拒的条目丢弃并记日志。[context] 用来识别本应用自己的 provider 与读取授权。
         */
        fun fromIntent(
            context: Context,
            intent: Intent?,
        ): SharePayload? {
            if (intent == null) return null
            val action = intent.action
            if (action != Intent.ACTION_SEND && action != Intent.ACTION_SEND_MULTIPLE) return null
            val streams =
                if (action == Intent.ACTION_SEND_MULTIPLE) {
                    intent.parcelableArrayList(Intent.EXTRA_STREAM)
                } else {
                    listOfNotNull(intent.parcelable(Intent.EXTRA_STREAM))
                }
            val hasReadGrant = intent.flags and Intent.FLAG_GRANT_READ_URI_PERMISSION != 0
            val accepted =
                streams.filter { uri ->
                    val rejection = ShareUriPolicy.check(context, uri, hasReadGrant)
                    if (rejection != null) {
                        com.redcode.im.androidapp.core.logging.AppLog.w("share", "stream rejected reason=$rejection scheme=${uri.scheme}")
                    }
                    rejection == null
                }
            return from(
                text = intent.getCharSequenceExtra(Intent.EXTRA_TEXT)?.toString(),
                subject = intent.getStringExtra(Intent.EXTRA_SUBJECT),
                streams = accepted,
                mimeType = intent.type,
            )
        }

        fun from(
            text: String?,
            subject: String?,
            streams: List<Uri>,
            mimeType: String?,
        ): SharePayload? =
            SharePayload(text = mergeText(text, subject), uris = limitStreams(streams), mimeType = mimeType).takeUnless { it.isEmpty }

        /** 主题与正文合并：主题不重复出现在正文里时放在第一行；都为空返回 null。 */
        fun mergeText(
            text: String?,
            subject: String?,
        ): String? {
            val body = text?.trim()?.takeIf { it.isNotEmpty() }
            val title = subject?.trim()?.takeIf { it.isNotEmpty() && body?.contains(it) != true }
            return listOfNotNull(title, body).joinToString("\n").takeIf { it.isNotEmpty() }
        }

        /** 去重并限量。 */
        fun <T> limitStreams(streams: List<T>): List<T> = streams.distinct().take(MAX_ITEMS)
    }
}

/**
 * 分享附件 Uri 的来源校验（防混淆代理）：本应用以自己的身份读取 Uri，若接受 `file://` 或本应用自己的
 * provider，第三方应用就能借“分享”把本应用私有文件（数据库、偏好、诊断日志等）作为附件外发。
 * - 只接受 `content://`；`file://` 与其它 scheme 一律拒绝；
 * - authority（去掉多用户前缀 `<userId>@`）属于本应用（等于包名、以“包名.”开头，或系统解析出的 provider 归属本包）时拒绝；
 * - 外部 Uri 需随 Intent 带 [Intent.FLAG_GRANT_READ_URI_PERMISSION]，或本应用对该 Uri 已有读权限
 *   （provider 自身对外开放）；都没有时拒绝，不靠本应用身份越权读取。
 */
object ShareUriPolicy {
    enum class Rejection { NotContent, MissingAuthority, OwnProvider, NoReadPermission }

    /** 纯逻辑判定，供单测覆盖。[providerPackage] 为系统解析出的 provider 所属包，解析不到为 null。 */
    fun check(
        scheme: String?,
        authority: String?,
        ownPackage: String,
        providerPackage: String?,
        readable: Boolean,
    ): Rejection? {
        if (!scheme.equals("content", ignoreCase = true)) return Rejection.NotContent
        val bare = authority?.substringAfter('@')?.trim()?.lowercase().orEmpty()
        if (bare.isEmpty()) return Rejection.MissingAuthority
        val own = ownPackage.lowercase()
        if (bare == own || bare.startsWith("$own.") || providerPackage == ownPackage) return Rejection.OwnProvider
        if (!readable) return Rejection.NoReadPermission
        return null
    }

    /** 带 Android 依赖的入口：解析 provider 归属并检查读取授权。分享发送前（读取附件之前）再校验一次。 */
    fun check(
        context: Context,
        uri: Uri,
        hasReadGrant: Boolean,
    ): Rejection? {
        val authority = uri.authority
        val bare = authority?.substringAfter('@')
        val providerPackage =
            bare?.takeIf { it.isNotBlank() }?.let { runCatching { context.packageManager.resolveContentProvider(it, 0)?.packageName }.getOrNull() }
        val readable =
            hasReadGrant ||
                runCatching {
                    context.checkUriPermission(uri, Process.myPid(), Process.myUid(), Intent.FLAG_GRANT_READ_URI_PERMISSION) ==
                        PackageManager.PERMISSION_GRANTED
                }.getOrDefault(false)
        return check(uri.scheme, authority, context.packageName, providerPackage, readable)
    }
}

@Suppress("DEPRECATION")
private fun Intent.parcelable(key: String): Uri? =
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) getParcelableExtra(key, Uri::class.java) else getParcelableExtra(key)

@Suppress("DEPRECATION")
private fun Intent.parcelableArrayList(key: String): List<Uri> =
    (
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            getParcelableArrayListExtra(key, Uri::class.java)
        } else {
            getParcelableArrayListExtra<Uri>(key)
        }
    ).orEmpty().filterNotNull()

/**
 * 已确认、等待目标会话打开后发送的分享内容。会话页按 roomId 取走（只取一次）。
 * 审查 #9：记录带确认时间，超过 [TTL_MILLIS] 未被取走即作废（目标会话没打开时，以后再进该会话不会把旧分享发出去）；
 * 会话结束 / 换号时 [clear]。
 */
object PendingShareStore {
    data class Entry(val roomId: String, val payload: SharePayload, val confirmedAtMillis: Long)

    /** 确认后到会话页取走通常在 1 秒内；留足冷启动、恢复与慢设备的余量。 */
    const val TTL_MILLIS = 60_000L

    @Volatile internal var clock: () -> Long = { android.os.SystemClock.elapsedRealtime() }

    private val state = MutableStateFlow<Entry?>(null)
    val pending: StateFlow<Entry?> = state.asStateFlow()

    fun put(roomId: String, payload: SharePayload) {
        state.value = Entry(roomId, payload, clock())
        com.redcode.im.androidapp.core.logging.AppLog.i(
            "share",
            "confirmed room=${com.redcode.im.androidapp.core.logging.logId(roomId)} text=${payload.text != null} items=${payload.uris.size}",
        )
    }

    @Synchronized
    fun take(roomId: String): SharePayload? {
        val entry = state.value?.takeIf { it.roomId == roomId } ?: return null
        state.value = null
        if (clock() - entry.confirmedAtMillis > TTL_MILLIS) {
            com.redcode.im.androidapp.core.logging.AppLog.w("share", "expired room=${com.redcode.im.androidapp.core.logging.logId(roomId)}")
            return null
        }
        com.redcode.im.androidapp.core.logging.AppLog.i("share", "sending room=${com.redcode.im.androidapp.core.logging.logId(roomId)}")
        return entry.payload
    }

    @Synchronized
    fun clear() {
        state.value = null
    }
}
