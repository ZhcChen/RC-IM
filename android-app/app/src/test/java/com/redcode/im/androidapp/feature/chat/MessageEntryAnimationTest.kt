package com.redcode.im.androidapp.feature.chat

import androidx.compose.animation.core.Animatable
import androidx.compose.runtime.MonotonicFrameClock
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 每 16ms 一帧的虚拟时钟，配合 runTest 的虚拟时间推进。 */
private class VirtualFrameClock : MonotonicFrameClock {
    private var frameNanos = 0L

    override suspend fun <R> withFrameNanos(onFrame: (frameTimeNanos: Long) -> R): R {
        delay(16)
        frameNanos += 16_000_000L
        return onFrame(frameNanos)
    }
}

@OptIn(ExperimentalCoroutinesApi::class)
class MessageEntryAnimationTest {
    @Test
    fun freshEntryAnimatesFromZeroToFullyVisible() =
        runTest {
            val progress = Animatable(1f)
            withContext(VirtualFrameClock()) {
                runMessageEntryAnimation(progress, freshEntry = true)
            }
            assertEquals(1f, progress.value)
        }

    @Test
    fun clearingFreshFlagMidAnimationStillEndsFullyVisible() =
        runTest {
            val progress = Animatable(1f)
            val clock = VirtualFrameClock()
            // 模拟 LaunchedEffect(freshEntry=true) 在动画中途被 freshEntry=false 取消。
            val first =
                launch(clock, start = CoroutineStart.UNDISPATCHED) {
                    runMessageEntryAnimation(progress, freshEntry = true)
                }
            advanceTimeBy(80)
            runCurrent()
            first.cancel()
            assertTrue("被取消时应停在半透明，复现原缺陷前提", progress.value < 1f)

            withContext(clock) {
                runMessageEntryAnimation(progress, freshEntry = false)
            }
            assertEquals(1f, progress.value)
        }

    @Test
    fun nonFreshEntryAlreadyVisibleStaysVisibleWithoutFrames() =
        runTest {
            val progress = Animatable(1f)
            // 未提供帧时钟：若误触发动画会抛异常。
            runMessageEntryAnimation(progress, freshEntry = false)
            assertEquals(1f, progress.value)
        }
}
