package com.redcode.im.androidapp.persistence

import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/** Shared by the Application: Activity recreation must not interrupt a live send. */
class ProcessStartupRecovery {
    private val mutex = Mutex()
    private var completed = false

    suspend fun awaitRecovery(recover: suspend () -> Unit) {
        mutex.withLock {
            if (!completed) {
                recover()
                completed = true
            }
        }
    }
}
