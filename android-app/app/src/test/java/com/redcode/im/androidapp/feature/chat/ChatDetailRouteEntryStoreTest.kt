package com.redcode.im.androidapp.feature.chat

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertSame
import org.junit.Test

class ChatDetailRouteEntryStoreTest {
    @Test
    fun sameRoomNewRouteEntryGetsNewIdentityAndInstance() {
        val store = store()

        val first = store.enter("room-1")
        store.dispose(first.key)
        val second = store.enter("room-1")

        assertNotEquals(first.key, second.key)
        assertNotSame(first.value, second.value)
        assertEquals(listOf("room-1", "room-1"), createdRoomIds)
        assertEquals(1, first.value.closeCount)
    }

    @Test
    fun childRouteLookupReusesEntryWithoutCreatingOrClosingViewModel() {
        val store = store()
        val entry = store.enter("room-1")

        val childRouteValue = store.get(entry.key)?.value
        val poppedBackValue = store.get(entry.key)?.value

        assertSame(entry.value, childRouteValue)
        assertSame(entry.value, poppedBackValue)
        assertEquals(listOf("room-1"), createdRoomIds)
        assertEquals(0, entry.value.closeCount)
    }

    @Test
    fun rapidReopenBeforeOldDisposeKeepsNewEntryAndClosesEachEntryAtMostOnce() {
        val store = store()
        val oldEntry = store.enter("room-1")
        store.claim(oldEntry.key)
        val newEntry = store.enter("room-1")

        store.dispose(oldEntry.key)
        store.dispose(oldEntry.key)

        assertSame(newEntry.value, store.get(newEntry.key)?.value)
        assertEquals(1, oldEntry.value.closeCount)
        assertEquals(0, newEntry.value.closeCount)

        store.dispose(newEntry.key)
        assertEquals(1, newEntry.value.closeCount)
    }

    @Test
    fun rapidOpenBeforeCompositionClosesSupersededUnclaimedEntry() {
        val store = store()
        val superseded = store.enter("room-1")

        val latest = store.enter("room-2")

        assertEquals(1, superseded.value.closeCount)
        assertEquals(null, store.get(superseded.key))
        assertSame(latest, store.get(latest.key))
    }

    private val createdRoomIds = mutableListOf<String>()

    private fun store(): ChatDetailRouteEntryStore<CloseSpy> =
        ChatDetailRouteEntryStore(
            factory = { roomId ->
                createdRoomIds += roomId
                CloseSpy()
            },
            close = CloseSpy::close,
        )

    private class CloseSpy {
        var closeCount = 0

        fun close() {
            closeCount += 1
        }
    }
}
