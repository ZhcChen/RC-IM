package com.redcode.im.androidapp.feature.notifications

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.test.StandardTestDispatcher
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 审查 #3：快捷回复超时只停止等待，不取消已发出的发送；结果晚到时更新通知；取消不被吞掉。 */
@OptIn(ExperimentalCoroutinesApi::class)
class NotificationReplyRunnerTest {
    @After
    fun tearDown() {
        NotificationReplyBridge.unregister(currentSender ?: return)
    }

    private var currentSender: NotificationReplyBridge.Sender? = null

    @Test
    fun fastResultReturnedDirectly() = runTest {
        val processScope = TestScope(StandardTestDispatcher(testScheduler))
        val runner = NotificationReplyRunner(processScope, awaitMillis = 8_000) { _, _ -> true }
        val late = mutableListOf<NotificationReplyState>()
        val state = async { runner.run("room", "hola") { late += it } }
        processScope.advanceUntilIdle()
        advanceUntilIdle()
        assertEquals(NotificationReplyState.Sent, state.await())
        assertTrue(late.isEmpty())
    }

    @Test
    fun timeoutKeepsSendingAndReportsLateResult() = runTest {
        val processScope = TestScope(StandardTestDispatcher(testScheduler))
        val gate = CompletableDeferred<Boolean>()
        var sendCompleted = false
        var sendCancelled = false
        val runner =
            NotificationReplyRunner(processScope, awaitMillis = 8_000) { _, _ ->
                try {
                    gate.await().also { sendCompleted = true }
                } catch (error: CancellationException) {
                    sendCancelled = true
                    throw error
                }
            }
        val late = mutableListOf<NotificationReplyState>()
        val state = async { runner.run("room", "hola") { late += it } }
        testScheduler.advanceTimeBy(8_001)
        testScheduler.runCurrent()
        // 接收器窗口内没有结果：通知先显示“发送中”，发送本身没有被取消。
        assertEquals(NotificationReplyState.Sending, state.await())
        assertFalse(sendCancelled)
        assertTrue(late.isEmpty())
        gate.complete(true)
        processScope.advanceUntilIdle()
        assertTrue(sendCompleted)
        assertEquals(listOf(NotificationReplyState.Sent), late)
    }

    @Test
    fun unavailableAndFailureStates() = runTest {
        val processScope = TestScope(StandardTestDispatcher(testScheduler))
        val unavailable = NotificationReplyRunner(processScope, 8_000) { _, _ -> null }
        val failed = NotificationReplyRunner(processScope, 8_000) { _, _ -> false }
        val a = async { unavailable.run("r", "t") {} }
        val b = async { failed.run("r", "t") {} }
        processScope.advanceUntilIdle()
        advanceUntilIdle()
        assertEquals(NotificationReplyState.Unavailable, a.await())
        assertEquals(NotificationReplyState.Failed, b.await())
    }

    @Test
    fun bridgeRethrowsCancellationButMapsErrorsToFalse() = runTest {
        val failing = NotificationReplyBridge.Sender { _, _ -> error("boom") }
        currentSender = failing
        NotificationReplyBridge.register(failing)
        assertEquals(false, NotificationReplyBridge.send("r", "t"))

        val cancelling = NotificationReplyBridge.Sender { _, _ -> awaitCancellation() }
        currentSender = cancelling
        NotificationReplyBridge.register(cancelling)
        var continuedAfterCancel = false
        val job =
            async {
                NotificationReplyBridge.send("r", "t")
                // 旧实现 runCatching 吞掉取消、返回 false 后会继续执行到这里。
                continuedAfterCancel = true
            }
        testScheduler.runCurrent()
        job.cancel()
        testScheduler.runCurrent()
        assertTrue(job.isCancelled)
        assertFalse("取消必须向上传播，不能变成 false 继续执行", continuedAfterCancel)

        NotificationReplyBridge.unregister(cancelling)
        assertNull(NotificationReplyBridge.send("r", "t"))
    }
}
