package com.redcode.im.androidapp

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.material3.Text
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.junit4.createComposeRule
import com.redcode.im.androidapp.ui.components.RedCodeSubpageStack
import com.redcode.im.androidapp.ui.components.SubpageRoute
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Rule
import org.junit.Test

class RedCodeSubpageStackUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun routeTokenControlsCompositionIdentityAcrossSameRoomReentry() {
        val stack = mutableStateOf(listOf(SubpageRoute(token = "chat:room-1:entry-1", depth = 0)))
        val nextIdentity = AtomicInteger()
        val identities = ConcurrentHashMap<String, Int>()

        composeRule.setContent {
            RedCodeTheme {
                RedCodeSubpageStack(
                    stack = stack.value,
                    modifier = Modifier.fillMaxSize(),
                ) { route ->
                    val identity = remember { nextIdentity.incrementAndGet() }
                    SideEffect { identities[route.token] = identity }
                    Box(Modifier.fillMaxSize())
                }
            }
        }

        composeRule.waitForIdle()
        val firstIdentity = requireNotNull(identities["chat:room-1:entry-1"])

        composeRule.runOnIdle {
            stack.value = listOf(SubpageRoute(token = "chat:room-1:entry-1", depth = 0, payload = "updated"))
        }
        composeRule.waitForIdle()
        assertEquals(firstIdentity, identities["chat:room-1:entry-1"])

        composeRule.runOnIdle {
            stack.value = listOf(SubpageRoute(token = "chat:room-1:entry-2", depth = 0))
        }
        composeRule.waitForIdle()
        assertNotEquals(firstIdentity, identities["chat:room-1:entry-2"])
    }

    @Test
    fun onlyTopPageExposesSemanticsAndBackRestoresRetainedParentAndBase() {
        val parent = SubpageRoute("parent", depth = 1)
        val child = SubpageRoute("child", depth = 2)
        val stack = mutableStateOf(emptyList<SubpageRoute>())
        val nextIdentity = AtomicInteger()
        val identities = ConcurrentHashMap<String, Int>()
        val parentDisposals = AtomicInteger()
        val baseDisposals = AtomicInteger()
        composeRule.setContent {
            RedCodeTheme {
                RedCodeSubpageStack(
                    stack = stack.value,
                    baseContent = {
                        val identity = remember { nextIdentity.incrementAndGet() }
                        SideEffect { identities["base"] = identity }
                        DisposableEffect(Unit) { onDispose { baseDisposals.incrementAndGet() } }
                        Text("Base", Modifier.testTag("base-control"))
                    },
                ) { route ->
                    val identity = remember { nextIdentity.incrementAndGet() }
                    SideEffect { identities[route.token] = identity }
                    DisposableEffect(route.token) {
                        onDispose { if (route.token == "parent") parentDisposals.incrementAndGet() }
                    }
                    Box(Modifier.fillMaxSize().testTag("page-${route.token}")) {
                        Text(route.token, Modifier.testTag("shared-toolbar"))
                    }
                }
            }
        }
        composeRule.onNodeWithTag("base-control").assertIsDisplayed()
        val baseIdentity = identities["base"]
        composeRule.runOnIdle { stack.value = listOf(parent) }
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("base-control").assertDoesNotExist()
        composeRule.onNodeWithTag("page-parent").assertIsDisplayed()
        val parentIdentity = identities["parent"]
        assertEquals("Parent must remain alive after initial entry", 0, parentDisposals.get())

        composeRule.runOnIdle { stack.value = listOf(parent, child) }
        composeRule.waitForIdle()
        composeRule.onAllNodesWithTag("shared-toolbar").assertCountEquals(1)
        composeRule.onNodeWithTag("page-child").assertIsDisplayed()
        composeRule.onNodeWithTag("page-parent").assertDoesNotExist()
        composeRule.onNodeWithTag("base-control").assertDoesNotExist()
        assertEquals("Pushing child must retain parent identity", parentIdentity, identities["parent"])
        assertEquals("Pushing child must not dispose parent", 0, parentDisposals.get())

        composeRule.runOnIdle { stack.value = listOf(parent) }
        composeRule.waitForIdle()
        composeRule.onAllNodesWithTag("shared-toolbar").assertCountEquals(1)
        composeRule.onNodeWithTag("page-parent").assertIsDisplayed()
        composeRule.onNodeWithTag("page-child").assertDoesNotExist()
        assertEquals(parentIdentity, identities["parent"])
        assertEquals(0, parentDisposals.get())

        composeRule.runOnIdle { stack.value = emptyList() }
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("base-control").assertIsDisplayed()
        composeRule.onAllNodesWithTag("shared-toolbar").assertCountEquals(0)
        assertEquals(baseIdentity, identities["base"])
        assertEquals(0, baseDisposals.get())
        assertEquals(1, parentDisposals.get())
    }
}
