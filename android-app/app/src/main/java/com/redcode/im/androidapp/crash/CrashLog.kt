package com.redcode.im.androidapp.crash

/**
 * 应用统一日志门面（KTD3/U5）：`append(tag, message)` 写 logcat + 写环形缓冲，
 * 崩溃时由 [CrashReporter] 从 [buffer] 取快照。
 *
 * 同时暴露当前页面 / 媒体消息 key 上下文，媒体查看路径通过
 * [setActiveMediaKey] 标记活跃媒体（定位媒体闪退），崩溃记录随带上送。
 *
 * 生产代码使用 [instance] 单例；JVM 单测可注入自建 buffer 与 no-op logcat writer。
 */
class CrashLog(
    val buffer: InMemoryLogBuffer = InMemoryLogBuffer(),
    private val logcatWriter: (tag: String, message: String) -> Unit = { tag, message ->
        // 日志写入绝不抛异常；JVM 单测（无 Robolectric）下 android.util.Log 调用
        // 会抛 "not mocked"，由 runCatching 吞掉，避免污染缓冲写入
        runCatching { android.util.Log.w(tag, message) }
    },
) {
    @Volatile
    private var activePage: String? = null

    @Volatile
    private var activeMediaKey: String? = null

    fun append(tag: String, message: String) {
        logcatWriter(tag, message)
        buffer.append("[$tag] $message")
    }

    fun setActivePage(page: String?) {
        activePage = page
    }

    fun currentPage(): String? = activePage

    fun setActiveMediaKey(key: String?) {
        activeMediaKey = key
    }

    fun currentMediaMessageKey(): String? = activeMediaKey

    companion object {
        /** 全局单例，RedCodeApplication.onCreate 首条语句起可用。 */
        val instance = CrashLog()
    }
}
