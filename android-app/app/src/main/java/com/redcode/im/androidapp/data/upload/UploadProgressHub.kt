package com.redcode.im.androidapp.data.upload

import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map

/** 单个本地气泡的上传进度（按消息 id 独立）。 */
data class UploadProgress(
    val sentBytes: Long,
    val totalBytes: Long,
) {
    val fraction: Float
        get() = if (totalBytes <= 0L) 0f else (sentBytes.toFloat() / totalBytes.toFloat()).coerceIn(0f, 1f)

    /** 0..100 的整数百分比（向下取整，只有全部字节送达才显示 100）。 */
    val percent: Int
        get() = (fraction * 100f).toInt().coerceIn(0, 100)
}

/**
 * 上传进度总线：仓库层写入（已节流、单调），聊天页只订阅自己气泡对应的那一项，
 * 因此进度变化只会重组该气泡里的进度叶子节点，不触发整列表重组。
 */
class UploadProgressHub {
    private val state = MutableStateFlow<Map<String, UploadProgress>>(emptyMap())
    val all: StateFlow<Map<String, UploadProgress>> = state

    fun report(messageId: String, sentBytes: Long, totalBytes: Long) {
        val next = UploadProgress(sentBytes.coerceAtLeast(0L), totalBytes.coerceAtLeast(0L))
        state.value = state.value + (messageId to next)
    }

    private val jobs = ConcurrentHashMap<String, Job>()
    private val activeCount = MutableStateFlow(0)

    /** 正在进行的上传数；前台服务据此启停。 */
    val activeUploads: StateFlow<Int> = activeCount

    @Volatile
    private var onActiveChanged: ((Boolean) -> Unit)? = null

    /** 0↔N 切换时回调（true=有上传在进行）。由 Application 注册以拉起保活前台服务。 */
    fun setActiveListener(listener: ((Boolean) -> Unit)?) {
        onActiveChanged = listener
    }

    /** 登记一次上传的协程，使其可以脱离聊天页被取消，并计入活跃数。 */
    fun attach(messageId: String, job: Job) {
        val previous = jobs.put(messageId, job)
        if (previous == null) bump(+1)
    }

    fun detach(messageId: String) {
        if (jobs.remove(messageId) != null) bump(-1)
    }

    /** 用户在气泡上取消该条上传；返回是否找到了进行中的上传。 */
    fun cancel(messageId: String): Boolean {
        val job = jobs[messageId] ?: return false
        job.cancel()
        return true
    }

    @Synchronized
    private fun bump(delta: Int) {
        val before = activeCount.value
        val after = (before + delta).coerceAtLeast(0)
        activeCount.value = after
        if (before == 0 && after > 0) onActiveChanged?.invoke(true)
        if (before > 0 && after == 0) onActiveChanged?.invoke(false)
    }

    fun clear(messageId: String) {
        if (messageId in state.value) state.value = state.value - messageId
    }

    /** 当前时刻的进度快照；给 Compose 的初始值用，避免在组合里直接读 StateFlow.value。 */
    fun currentOf(messageId: String): UploadProgress? = state.value[messageId]

    fun progressOf(messageId: String): Flow<UploadProgress?> =
        state.map { it[messageId] }.distinctUntilChanged()

    companion object {
        /** 进程内共享实例，由 AppContainer 注入仓库与 ViewModel；测试可自建实例。 */
        val shared = UploadProgressHub()
    }
}
