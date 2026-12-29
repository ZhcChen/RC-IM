package com.redcode.im.androidapp

import android.content.res.Configuration
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.SideEffect
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.ui.theme.RedCodeTheme
import com.redcode.im.androidapp.ui.theme.RedCodeThemeTokens
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Rule
import org.junit.Test

class SharedLayoutUiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test fun visualScale360DpFont1PreservesPlatformDensity() = verifyVisualScale(360, 1f)
    @Test fun narrowWindowPreservesPlatformDensity() = verifyVisualScale(347, 1f)
    @Test fun visualScale360DpFont15PreservesPlatformDensity() = verifyVisualScale(360, 1.5f)
    @Test fun visualScale393DpFont1PreservesPlatformDensity() = verifyVisualScale(393, 1f)
    @Test fun visualScale393DpFont15PreservesPlatformDensity() = verifyVisualScale(393, 1.5f)
    @Test fun visualScale448DpFont1PreservesPlatformDensity() = verifyVisualScale(448, 1f)
    @Test fun visualScale448DpFont15PreservesPlatformDensity() = verifyVisualScale(448, 1.5f)

    private fun verifyVisualScale(width: Int, fontScale: Float) {
        val supplied = Density(2f, fontScale)
        var observedDensity: Density? = null
        var observedScale = 0f
        var observedBodyFontSize = 0f
        composeRule.setContent {
            Fixture(width, supplied) {
                val density = LocalDensity.current
                val scale = RedCodeThemeTokens.visualScale
                val bodyFontSize = MaterialTheme.typography.bodyMedium.fontSize.value
                SideEffect {
                    observedDensity = density
                    observedScale = scale
                    observedBodyFontSize = bodyFontSize
                }
                Box(Modifier.size(RedCodeThemeTokens.visualDp(100.dp)).testTag("scaled-box"))
                Text("Body", modifier = Modifier.testTag("scaled-text"), style = MaterialTheme.typography.bodyMedium)
            }
        }
        composeRule.runOnIdle {
            assertSame("Theme must preserve the platform density object", supplied, observedDensity)
            assertEquals(2f, observedDensity!!.density, 0f)
            assertEquals(fontScale, observedDensity!!.fontScale, 0f)
            assertEquals(1f, observedScale, 0f)
            assertEquals(if (width < 360) 13f else 14f, observedBodyFontSize, 0f)
        }
        assertEquals(100f, bounds("scaled-box").width / supplied.density, 0.5f)
        composeRule.onNodeWithTag("scaled-text").assertIsDisplayed()
    }

    @Composable
    private fun Fixture(width: Int, density: Density, content: @Composable () -> Unit) {
        val configuration = Configuration(LocalConfiguration.current).apply { screenWidthDp = width; fontScale = density.fontScale }
        CompositionLocalProvider(LocalDensity provides density, LocalConfiguration provides configuration) {
            RedCodeTheme { Column(Modifier.width(width.dp)) { content() } }
        }
    }

    private fun bounds(tag: String): Rect = composeRule.onNodeWithTag(tag, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
}
