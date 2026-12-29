package com.redcode.im.androidapp.update

import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.time.Duration
import kotlin.coroutines.coroutineContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.ensureActive
import okhttp3.Call
import okhttp3.OkHttpClient
import okhttp3.Request
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

/** 更新包下载超时：沿用上传超时思路——read 超时即“无进展”超时，另设总时长兜底。 */
data class UpdateDownloadTimeouts(
    val connect: Duration = Duration.ofSeconds(15),
    val noProgress: Duration = Duration.ofSeconds(60),
    val total: Duration = Duration.ofMinutes(15),
)

class UpdateHttpException(val statusCode: Int) : IOException(AppText.string(R.string.g4_download_http_failed, statusCode))

/**
 * OkHttp 流式下载。使用独立的无拦截器客户端：签名直链不带登录令牌（不会有 Authorization 头）。
 */
class OkHttpUpdateDownloader(
    timeouts: UpdateDownloadTimeouts = UpdateDownloadTimeouts(),
    private val progressIntervalMillis: Long = 150,
    /** 阻塞读写所在的调度器；单测可换成单线程调度器复现“IO 线程被占满”。 */
    private val ioDispatcher: CoroutineDispatcher = Dispatchers.IO,
) : UpdateDownloader {
    private val client: OkHttpClient =
        OkHttpClient.Builder()
            .connectTimeout(timeouts.connect)
            .readTimeout(timeouts.noProgress)
            .writeTimeout(timeouts.noProgress)
            .callTimeout(timeouts.total)
            .build()

    override suspend fun download(
        url: String,
        target: File,
        onProgress: (received: Long, total: Long?) -> Unit,
    ) {
        val request = Request.Builder().url(url).get().build()
        val call = client.newCall(request)
        coroutineScope {
            // 阻塞读写不响应协程取消。取消信号在调用方协程（不在被阻塞的 IO 线程上）里处理：
            // await 被取消时直接 cancel 掉 OkHttp Call（关闭 socket），阻塞的读写随即抛 IOException 退出。
            // 不能放在 IO 上的旁路协程里做：那个协程可能还排在被阻塞线程的本地队列里没开始，
            // 被取消时 finally 根本不会执行（Windows 上 5 次 4 次卡到服务端断开）。
            val transfer = async(ioDispatcher) { transfer(call, target, onProgress) }
            try {
                transfer.await()
            } catch (error: CancellationException) {
                call.cancel()
                throw error
            }
        }
    }

    private suspend fun transfer(
        call: Call,
        target: File,
        onProgress: (received: Long, total: Long?) -> Unit,
    ) {
        try {
            call.execute().use { response ->
                if (!response.isSuccessful) throw UpdateHttpException(response.code)
                val body = response.body
                val total = body.contentLength().takeIf { it > 0 }
                val output =
                    try {
                        FileOutputStream(target)
                    } catch (error: IOException) {
                        throw UpdateStorageException(AppText.string(R.string.g4_update_cannot_write_package), error)
                    }
                output.use { sink ->
                    val buffer = ByteArray(BUFFER_SIZE)
                    var received = 0L
                    var lastReport = 0L
                    val input = body.byteStream()
                    while (true) {
                        coroutineContext.ensureActive()
                        val read = input.read(buffer)
                        if (read < 0) break
                        try {
                            sink.write(buffer, 0, read)
                        } catch (error: IOException) {
                            throw UpdateStorageException(AppText.string(R.string.g4_update_cannot_write_package), error)
                        }
                        received += read
                        val now = System.nanoTime() / 1_000_000
                        if (now - lastReport >= progressIntervalMillis) {
                            lastReport = now
                            onProgress(received, total)
                        }
                    }
                    onProgress(received, total)
                }
            }
        } catch (error: IOException) {
            // 协程被取消时 call.cancel() 会让读写抛 IOException：还原为取消，避免被当成网络错误。
            coroutineContext.ensureActive()
            throw error
        }
    }

    private companion object {
        const val BUFFER_SIZE = 64 * 1024
    }
}
