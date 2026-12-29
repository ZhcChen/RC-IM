package com.redcode.im.androidapp.data.preferences

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

// 019 FR-031：自动下载矩阵（设备级，不上服务端）。网络类型（移动数据 / Wi-Fi）× 会话类型（私聊 / 群聊）× 媒体类型
// （图片 / 视频 / 文件）+ 每种网络的大小上限。聊天页按 [AutoDownloadPolicy.shouldAutoDownload] 判断单个附件是否自动下载。

enum class AutoDownloadNetwork { Cellular, Wifi }

enum class AutoDownloadRoomType { Direct, Group }

enum class AutoDownloadMediaType { Image, Video, File }

/** 某种媒体在某种网络下对哪些会话自动下载。 */
@Serializable
data class AutoDownloadTargets(
    val direct: Boolean = false,
    val group: Boolean = false,
) {
    fun allows(roomType: AutoDownloadRoomType): Boolean =
        when (roomType) {
            AutoDownloadRoomType.Direct -> direct
            AutoDownloadRoomType.Group -> group
        }

    companion object {
        val None = AutoDownloadTargets()
        val All = AutoDownloadTargets(direct = true, group = true)

        /** 设置页的四档：关闭 / 仅私聊 / 仅群聊 / 私聊和群聊。 */
        val options: List<AutoDownloadTargets> = listOf(None, AutoDownloadTargets(direct = true), AutoDownloadTargets(group = true), All)
    }
}

/** 一种网络下的规则：三种媒体的会话范围 + 大小上限（字节，null 表示不限）。 */
@Serializable
data class AutoDownloadNetworkRule(
    val image: AutoDownloadTargets = AutoDownloadTargets.All,
    val video: AutoDownloadTargets = AutoDownloadTargets.None,
    val file: AutoDownloadTargets = AutoDownloadTargets.None,
    val maxBytes: Long? = AutoDownloadPreferences.MB * 5,
) {
    fun targets(mediaType: AutoDownloadMediaType): AutoDownloadTargets =
        when (mediaType) {
            AutoDownloadMediaType.Image -> image
            AutoDownloadMediaType.Video -> video
            AutoDownloadMediaType.File -> file
        }

    fun with(mediaType: AutoDownloadMediaType, targets: AutoDownloadTargets): AutoDownloadNetworkRule =
        when (mediaType) {
            AutoDownloadMediaType.Image -> copy(image = targets)
            AutoDownloadMediaType.Video -> copy(video = targets)
            AutoDownloadMediaType.File -> copy(file = targets)
        }
}

@Serializable
data class AutoDownloadPreferences(
    /** 移动数据：默认只自动下载 5 MB 以内的图片。 */
    val cellular: AutoDownloadNetworkRule = AutoDownloadNetworkRule(),
    /** Wi-Fi：默认图片、视频、文件都自动下载，50 MB 以内。 */
    val wifi: AutoDownloadNetworkRule =
        AutoDownloadNetworkRule(
            image = AutoDownloadTargets.All,
            video = AutoDownloadTargets.All,
            file = AutoDownloadTargets.All,
            maxBytes = MB * 50,
        ),
) {
    fun rule(network: AutoDownloadNetwork): AutoDownloadNetworkRule =
        when (network) {
            AutoDownloadNetwork.Cellular -> cellular
            AutoDownloadNetwork.Wifi -> wifi
        }

    fun with(network: AutoDownloadNetwork, rule: AutoDownloadNetworkRule): AutoDownloadPreferences =
        when (network) {
            AutoDownloadNetwork.Cellular -> copy(cellular = rule)
            AutoDownloadNetwork.Wifi -> copy(wifi = rule)
        }

    companion object {
        const val MB = 1024L * 1024L

        /** 设置页的大小上限选项（null = 不限）。 */
        val sizeLimitOptions: List<Long?> = listOf(MB, MB * 5, MB * 10, MB * 20, MB * 50, MB * 100, null)
    }
}

object AutoDownloadPolicy {
    /**
     * 单个附件是否自动下载：[network] 为 null（离线 / 未知）时不下载；该网络下该媒体对此会话类型关闭时不下载；
     * 已知大小超过上限时不下载（大小未知时按允许处理，由下载管线自身的上限兜底）。
     */
    fun shouldAutoDownload(
        network: AutoDownloadNetwork?,
        roomType: AutoDownloadRoomType,
        mediaType: AutoDownloadMediaType,
        size: Long?,
        prefs: AutoDownloadPreferences,
    ): Boolean {
        val rule = prefs.rule(network ?: return false)
        if (!rule.targets(mediaType).allows(roomType)) return false
        val limit = rule.maxBytes ?: return true
        return size == null || size <= limit
    }

    /** 按 MIME 归类（image、video 前缀；语音不在矩阵内，其它都按文件）；语音返回 null（语音始终随消息加载）。 */
    fun mediaType(mime: String?, fileName: String? = null): AutoDownloadMediaType? {
        val type = mime?.trim()?.lowercase().orEmpty()
        val ext = fileName?.substringAfterLast('.', "")?.lowercase().orEmpty()
        return when {
            type.startsWith("image/") || ext in setOf("jpg", "jpeg", "png", "webp", "gif", "heic", "heif") -> AutoDownloadMediaType.Image
            type.startsWith("video/") || ext in setOf("mp4", "mov", "webm", "mkv", "3gp", "m4v") -> AutoDownloadMediaType.Video
            type.startsWith("audio/") -> null
            else -> AutoDownloadMediaType.File
        }
    }

    /** 当前网络：不计流量（Wi-Fi / 以太网）→ Wi-Fi，其它可用网络 → 移动数据，没有网络 → null。 */
    fun currentNetwork(context: Context): AutoDownloadNetwork? {
        val manager = context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return null
        val caps = runCatching { manager.getNetworkCapabilities(manager.activeNetwork) }.getOrNull() ?: return null
        if (!caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)) return null
        return if (caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)) AutoDownloadNetwork.Wifi else AutoDownloadNetwork.Cellular
    }
}

object AutoDownloadPreferencesCodec {
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }

    fun encode(value: AutoDownloadPreferences): String = json.encodeToString(value)

    /** 解析失败或为空时回落默认值。 */
    fun decode(raw: String?): AutoDownloadPreferences =
        raw?.takeIf { it.isNotBlank() }?.let { runCatching { json.decodeFromString<AutoDownloadPreferences>(it) }.getOrNull() } ?: AutoDownloadPreferences()
}

interface AutoDownloadPreferenceStore {
    val state: StateFlow<AutoDownloadPreferences>

    fun update(transform: (AutoDownloadPreferences) -> AutoDownloadPreferences)
}

class InMemoryAutoDownloadPreferenceStore(initial: AutoDownloadPreferences = AutoDownloadPreferences()) : AutoDownloadPreferenceStore {
    private val mutable = MutableStateFlow(initial)
    override val state: StateFlow<AutoDownloadPreferences> = mutable.asStateFlow()

    @Synchronized
    override fun update(transform: (AutoDownloadPreferences) -> AutoDownloadPreferences) {
        mutable.value = transform(mutable.value)
    }
}

/**
 * 本机持久化（SharedPreferences，JSON 一份）。设备级设置，不随账号切换；进程内单例，设置页与聊天页共用 [get]。
 */
class SharedPreferencesAutoDownloadPreferenceStore private constructor(context: Context) : AutoDownloadPreferenceStore {
    private val prefs = context.applicationContext.getSharedPreferences("redcode_auto_download", Context.MODE_PRIVATE)
    private val mutable = MutableStateFlow(AutoDownloadPreferencesCodec.decode(prefs.getString(KEY, null)))
    override val state: StateFlow<AutoDownloadPreferences> = mutable.asStateFlow()

    @Synchronized
    override fun update(transform: (AutoDownloadPreferences) -> AutoDownloadPreferences) {
        val next = transform(mutable.value)
        mutable.value = next
        prefs.edit().putString(KEY, AutoDownloadPreferencesCodec.encode(next)).apply()
    }

    companion object {
        private const val KEY = "matrix"

        @Volatile
        private var instance: SharedPreferencesAutoDownloadPreferenceStore? = null

        fun get(context: Context): SharedPreferencesAutoDownloadPreferenceStore =
            instance ?: synchronized(this) { instance ?: SharedPreferencesAutoDownloadPreferenceStore(context).also { instance = it } }
    }
}
