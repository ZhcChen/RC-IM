package com.redcode.im.androidapp.realtime

interface RedCodeWebSocket {
    fun send(text: String): Boolean

    fun close(code: Int, reason: String?): Boolean

    fun cancel()
}

interface RedCodeWebSocketListener {
    fun onOpen(webSocket: RedCodeWebSocket)

    fun onMessage(text: String)

    /** 二进制帧（`format=proto` 连接的下行推送）。 */
    fun onMessage(bytes: ByteArray) {}

    fun onClosing(code: Int, reason: String)

    fun onClosed(code: Int, reason: String)

    fun onFailure(error: Throwable)
}

interface WebSocketConnector {
    fun connect(url: String, listener: RedCodeWebSocketListener): RedCodeWebSocket
}
