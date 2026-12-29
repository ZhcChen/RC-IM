package com.redcode.im.androidapp

import android.content.Intent
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 审查 #7：启动 Intent 只在首次创建时处理；saved state 恢复或从最近任务重投时不再处理。 */
class LaunchIntentPolicyTest {
    @Test
    fun handlesOnlyFreshLaunch() {
        assertTrue(LaunchIntentPolicy.shouldHandleLaunchIntent(restoredFromSavedState = false, intentFlags = 0))
        assertTrue(LaunchIntentPolicy.shouldHandleLaunchIntent(false, Intent.FLAG_ACTIVITY_NEW_TASK))
        assertFalse(LaunchIntentPolicy.shouldHandleLaunchIntent(restoredFromSavedState = true, intentFlags = 0))
        assertFalse(
            LaunchIntentPolicy.shouldHandleLaunchIntent(
                false,
                Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY,
            ),
        )
    }
}
