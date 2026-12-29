package com.redcode.im.androidapp.core.coroutines

import kotlinx.coroutines.CancellationException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class CancellableCatchingTest {
    @Test
    fun returnsSuccessForNormalBlock() {
        val result = runCatchingCancellable { 42 }
        assertTrue(result.isSuccess)
        assertEquals(42, result.getOrNull())
    }

    @Test
    fun wrapsNonCancellationExceptionAsFailure() {
        val boom = IllegalStateException("boom")
        val result = runCatchingCancellable<Int> { throw boom }
        assertTrue(result.isFailure)
        assertEquals(boom, result.exceptionOrNull())
    }

    @Test(expected = CancellationException::class)
    fun rethrowsCancellationException() {
        runCatchingCancellable { throw CancellationException("cancelled") }
    }

    @Test(expected = CancellationException::class)
    fun receiverVariantRethrowsCancellationException() {
        "ctx".runCatchingCancellable { throw CancellationException("cancelled") }
    }

    @Test
    fun receiverVariantWrapsNonCancellationException() {
        val result = "hello".runCatchingCancellable { length }
        assertEquals(5, result.getOrNull())
    }
}
