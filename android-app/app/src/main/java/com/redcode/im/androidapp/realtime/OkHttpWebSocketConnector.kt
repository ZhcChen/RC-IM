package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import com.redcode.im.androidapp.network.ClientVersionHeaders
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString

class OkHttpWebSocketConnector(
    private val client: OkHttpClient = OkHttpClient(),
    private val handshakeHeaders: Map<String, String> = ClientVersionHeaders.headers(),
) : WebSocketConnector {
    override fun connect(url: String, listener: RedCodeWebSocketListener): RedCodeWebSocket {
        val request = buildHandshakeRequest(url, handshakeHeaders)
        val webSocket =
            client.newWebSocket(
                request,
                object : WebSocketListener() {
                    override fun onOpen(webSocket: WebSocket, response: Response) {
                        listener.onOpen(OkHttpRedCodeWebSocket(webSocket))
                    }

                    override fun onMessage(webSocket: WebSocket, text: String) {
                        listener.onMessage(text)
                    }

                    override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                        listener.onMessage(bytes.toByteArray())
                    }

                    override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                        if (com.redcode.im.androidapp.BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "WebSocket closing: $code")
                        listener.onClosing(code, reason)
                    }

                    override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                        if (com.redcode.im.androidapp.BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "WebSocket closed: $code")
                        listener.onClosed(code, reason)
                    }

                    override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                        if (com.redcode.im.androidapp.BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "WebSocket failed: ${t.javaClass.simpleName}")
                        listener.onFailure(mapHandshakeFailure(t, response?.code))
                    }
                },
            )
        return OkHttpRedCodeWebSocket(webSocket)
    }
}

/** WebSocket 握手请求：带客户端版本头（011 FR-052，服务端请求头优先于查询参数）。 */
internal fun buildHandshakeRequest(url: String, headers: Map<String, String>): Request =
    Request.Builder()
        .url(url)
        .also { builder -> headers.forEach { (name, value) -> builder.header(name, value) } }
        .build()

/**
 * 握手被服务端以 HTTP 426 拒绝时转成 [ClientUpgradeRequiredException]（并发出升级信号）；
 * 401/403 转成 [WebSocketHandshakeException]（实时连接走刷新令牌流程）；其余失败原样返回。
 */
internal fun mapHandshakeFailure(
    error: Throwable,
    statusCode: Int?,
    upgradeSignal: com.redcode.im.androidapp.network.ClientUpgradeSignal? = com.redcode.im.androidapp.network.ClientUpgradeSignal.shared,
): Throwable =
    when (statusCode) {
        ClientUpgradeRequiredException.HTTP_STATUS -> {
            upgradeSignal?.raise()
            ClientUpgradeRequiredException(statusCode = statusCode, message = error.message ?: "HTTP $statusCode", cause = error)
        }
        401, 403 -> WebSocketHandshakeException(statusCode = statusCode, message = "HTTP $statusCode", cause = error)
        else -> error
    }

private class OkHttpRedCodeWebSocket(
    private val delegate: WebSocket,
) : RedCodeWebSocket {
    override fun send(text: String): Boolean = delegate.send(text)

    override fun close(code: Int, reason: String?): Boolean = delegate.close(code, reason)

    override fun cancel() {
        delegate.cancel()
    }
}
