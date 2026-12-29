package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.data.chat.MessageSendFailure
import java.io.IOException
import java.net.SocketTimeoutException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class NetworkErrorPresentationTest {
    @Test
    fun classifiesWrappedAndMessageLessFailuresWithoutTreatingBusinessErrorsAsNetworkErrors() {
        assertEquals(NetworkErrorKind.Connection, MessageSendFailure("local-1", IOException()).networkErrorPresentation()?.kind)
        assertEquals(NetworkErrorKind.Timeout, SocketTimeoutException().networkErrorPresentation()?.kind)
        assertEquals(NetworkErrorKind.ServiceUnavailable, NetworkFailure(503, "internal").networkErrorPresentation()?.kind)
        assertNull(NetworkFailure(403, "denied").networkErrorPresentation())
        assertNull(IllegalArgumentException("invalid input").networkErrorPresentation())
    }

    @Test
    fun okHttpCallTimeoutInterruptedIoExceptionIsTimeout() {
        assertEquals(NetworkErrorKind.Timeout, java.io.InterruptedIOException("timeout").networkErrorPresentation()?.kind)
        assertEquals(
            NetworkErrorKind.Timeout,
            RuntimeException("wrap", java.io.InterruptedIOException("timeout")).networkErrorPresentation()?.kind,
        )
        // 其他 InterruptedIOException 仍按连接类处理，不误判为超时
        assertEquals(NetworkErrorKind.Connection, java.io.InterruptedIOException("interrupted").networkErrorPresentation()?.kind)
    }
}
