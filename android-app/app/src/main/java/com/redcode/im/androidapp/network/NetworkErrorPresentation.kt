package com.redcode.im.androidapp.network

import java.io.IOException
import java.io.InterruptedIOException
import java.net.SocketTimeoutException
import java.util.concurrent.TimeoutException

enum class NetworkErrorKind { Connection, Timeout, ServiceUnavailable }

data class NetworkErrorPresentation(val kind: NetworkErrorKind)

fun Throwable.networkErrorPresentation(): NetworkErrorPresentation? {
    val causes = generateSequence(this) { it.cause }.take(16).toList()
    val kind = when {
        causes.any {
            it is SocketTimeoutException || it is TimeoutException ||
                // okhttp3 callTimeout / okio 超时抛 InterruptedIOException("timeout")
                (it is InterruptedIOException && it.message?.contains("timeout", ignoreCase = true) == true)
        } -> NetworkErrorKind.Timeout
        causes.any { it is NetworkFailure && it.statusCode in 500..599 } -> NetworkErrorKind.ServiceUnavailable
        causes.any { it is IOException } -> NetworkErrorKind.Connection
        else -> return null
    }
    return NetworkErrorPresentation(kind)
}
