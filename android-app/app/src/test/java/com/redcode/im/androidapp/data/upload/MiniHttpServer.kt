package com.redcode.im.androidapp.data.upload

import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.concurrent.thread

class MiniRequest(
    val method: String,
    val path: String,
    val headers: Map<String, String>,
    /** 受 Content-Length 限制的请求体流；处理器可以只读一部分。 */
    val body: InputStream,
) {
    val contentLength: Long get() = headers["content-length"]?.toLongOrNull() ?: -1L
    fun readBodyText(): String = body.readBytes().toString(Charsets.UTF_8)
}

class MiniResponse(val code: Int, val body: String = "", val headers: Map<String, String> = emptyMap(), val close: Boolean = false)

/** 极简 HTTP/1.1 服务器（ServerSocket），用于不依赖 com.sun.net.httpserver/MockWebServer 的本地集成测试。 */
class MiniHttpServer(private val handler: (MiniRequest) -> MiniResponse) : AutoCloseable {
    private val server = ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"))
    private val sockets = CopyOnWriteArrayList<Socket>()
    val port: Int get() = server.localPort

    init {
        thread(isDaemon = true, name = "mini-http-accept") {
            while (!server.isClosed) {
                val socket = try { server.accept() } catch (_: Exception) { return@thread }
                sockets += socket
                thread(isDaemon = true, name = "mini-http-conn") { serve(socket) }
            }
        }
    }

    private fun serve(socket: Socket) {
        try {
            val input = BufferedInputStream(socket.getInputStream(), 64 * 1024)
            val output = socket.getOutputStream()
            while (true) {
                val requestLine = readLine(input) ?: return
                if (requestLine.isBlank()) return
                val (method, target) = requestLine.split(" ").let { it[0] to it[1] }
                val headers = linkedMapOf<String, String>()
                while (true) {
                    val line = readLine(input) ?: return
                    if (line.isEmpty()) break
                    val idx = line.indexOf(':')
                    headers[line.substring(0, idx).trim().lowercase()] = line.substring(idx + 1).trim()
                }
                val length = headers["content-length"]?.toLongOrNull() ?: 0L
                val limited = LimitedInputStream(input, length)
                val response = handler(MiniRequest(method, target.substringBefore('?'), headers, limited))
                if (!response.close) limited.drain()
                val bytes = response.body.toByteArray()
                val head = StringBuilder("HTTP/1.1 ${response.code} X\r\nContent-Length: ${bytes.size}\r\nContent-Type: application/json\r\n")
                response.headers.forEach { (k, v) -> head.append("$k: $v\r\n") }
                if (response.close) head.append("Connection: close\r\n")
                head.append("\r\n")
                output.write(head.toString().toByteArray())
                output.write(bytes)
                output.flush()
                if (response.close) return
            }
        } catch (_: Exception) {
        } finally {
            runCatching { socket.close() }
        }
    }

    private fun readLine(input: InputStream): String? {
        val buffer = ByteArrayOutputStream()
        while (true) {
            val b = input.read()
            if (b < 0) return if (buffer.size() == 0) null else buffer.toString(Charsets.ISO_8859_1)
            if (b == '\n'.code) return buffer.toString(Charsets.ISO_8859_1).trimEnd('\r')
            buffer.write(b)
        }
    }

    override fun close() {
        runCatching { server.close() }
        sockets.forEach { runCatching { it.close() } }
    }

    private class LimitedInputStream(private val delegate: InputStream, private var remaining: Long) : InputStream() {
        override fun read(): Int {
            if (remaining <= 0) return -1
            val b = delegate.read()
            if (b >= 0) remaining--
            return b
        }

        override fun read(b: ByteArray, off: Int, len: Int): Int {
            if (remaining <= 0) return -1
            val n = delegate.read(b, off, minOf(len.toLong(), remaining).toInt())
            if (n > 0) remaining -= n
            return n
        }

        fun drain() {
            val sink = ByteArray(64 * 1024)
            while (remaining > 0) {
                if (read(sink, 0, sink.size) < 0) break
            }
        }
    }
}
