package com.redcode.im.androidapp.feature.chat

import java.util.UUID

data class ChatDetailRouteEntry<T>(
    val key: String,
    val roomId: String,
    val value: T,
)

class ChatDetailRouteEntryStore<T>(
    private val factory: (String) -> T,
    private val close: (T) -> Unit,
) {
    private data class StoredEntry<T>(
        val entry: ChatDetailRouteEntry<T>,
        var claimed: Boolean = false,
    )

    private val entries = mutableMapOf<String, StoredEntry<T>>()

    fun enter(roomId: String): ChatDetailRouteEntry<T> {
        entries.values
            .filterNot { it.claimed }
            .map { it.entry.key }
            .forEach(::dispose)
        val entry =
            ChatDetailRouteEntry(
                key = UUID.randomUUID().toString(),
                roomId = roomId,
                value = factory(roomId),
            )
        entries[entry.key] = StoredEntry(entry)
        return entry
    }

    fun get(key: String): ChatDetailRouteEntry<T>? = entries[key]?.entry

    fun claim(key: String): ChatDetailRouteEntry<T>? =
        entries[key]?.also { it.claimed = true }?.entry

    fun dispose(key: String) {
        entries.remove(key)?.entry?.value?.let(close)
    }

    fun closeAll() {
        entries.keys.toList().forEach(::dispose)
    }
}
