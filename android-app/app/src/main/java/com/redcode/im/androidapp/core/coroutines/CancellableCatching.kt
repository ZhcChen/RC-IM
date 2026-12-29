package com.redcode.im.androidapp.core.coroutines

import kotlinx.coroutines.CancellationException

/**
 * 与 [runCatching] 语义一致，但会将 [CancellationException] 原样重抛，避免吞掉协程取消。
 */
inline fun <T> runCatchingCancellable(block: () -> T): Result<T> =
    try {
        Result.success(block())
    } catch (cancelled: CancellationException) {
        throw cancelled
    } catch (error: Throwable) {
        Result.failure(error)
    }

/**
 * 接收者版本，对应 `receiver.runCatching { ... }`，保留 [CancellationException] 传播。
 */
inline fun <T, R> T.runCatchingCancellable(block: T.() -> R): Result<R> =
    try {
        Result.success(block())
    } catch (cancelled: CancellationException) {
        throw cancelled
    } catch (error: Throwable) {
        Result.failure(error)
    }
