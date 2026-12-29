package com.redcode.im.androidapp.data.translation

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.io.InterruptedIOException
import java.net.SocketTimeoutException
import java.security.MessageDigest
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.StateFlow

/**
 * 走服务端 `/translate` 的翻译仓库。
 *
 * - 译文只在本进程内存里缓存（按 账号+语对+原文哈希，最多 [cacheCapacity] 条），不落盘；
 * - 失败不缓存，重试会重新请求；
 * - 同语言不请求；空文本、超长文本在发送前就拒绝。
 */
class RemoteTranslationRepository(
    private val remoteDataSource: TranslationRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
    private val cacheCapacity: Int = DEFAULT_CACHE_CAPACITY,
) : TranslationRepository {
    private val cache =
        object : LinkedHashMap<String, TranslationResult>(16, 0.75f, true) {
            override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, TranslationResult>?): Boolean =
                size > cacheCapacity
        }

    override suspend fun isAvailable(): Boolean {
        val token = requireToken()
        return try {
            remoteDataSource.status(token).available
        } catch (error: CancellationException) {
            throw error
        } catch (error: Throwable) {
            throw error.toTranslationFailure()
        }
    }

    override suspend fun translate(
        text: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
    ): TranslationResult = translate(text, source, target, emptyList())

    override suspend fun translate(
        text: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: List<TranslationContextMessage>,
    ): TranslationResult {
        val trimmed = text.trim()
        if (trimmed.isEmpty()) throw TranslationFailure(TranslationFailureKind.InvalidRequest, code = "empty_text")
        if (trimmed.codePointCount(0, trimmed.length) > MAX_TRANSLATION_CHARS) {
            throw TranslationFailure(TranslationFailureKind.TextTooLong, code = "text_too_long")
        }
        if (source == target) return TranslationResult(trimmed, source, target, cached = true)

        val token = requireToken()
        val key = cacheKey(session.value?.user?.id.orEmpty(), source, target, trimmed, context)
        synchronized(cache) { cache[key] }?.let { return it.copy(cached = true) }

        val response =
            try {
                remoteDataSource.translate(token, trimmed, source.code, target.code, context)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Throwable) {
                throw error.toTranslationFailure()
            }
        val result =
            TranslationResult(
                text = response.text,
                source = TranslationLanguage.fromCode(response.source) ?: source,
                target = TranslationLanguage.fromCode(response.target) ?: target,
                cached = response.cached,
            )
        synchronized(cache) { cache[key] = result }
        return result
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw TranslationFailure(TranslationFailureKind.SignedOut)

    private fun cacheKey(
        userId: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        text: String,
        context: List<TranslationContextMessage>,
    ): String {
        val digest = MessageDigest.getInstance("SHA-256")
        digest.update(userId.toByteArray())
        digest.update(0)
        digest.update(source.code.toByteArray())
        digest.update(0)
        digest.update(target.code.toByteArray())
        digest.update(0)
        digest.update(text.toByteArray())
        if (context.isNotEmpty()) {
            digest.update(0)
            for (item in context) {
                val roleBytes = item.role.toByteArray()
                val textBytes = item.text.toByteArray()
                digest.update(roleBytes.size.toString().toByteArray())
                digest.update(':'.code.toByte())
                digest.update(roleBytes)
                digest.update(textBytes.size.toString().toByteArray())
                digest.update(':'.code.toByte())
                digest.update(textBytes)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it.toInt() and 0xff) }
    }

    private companion object {
        const val DEFAULT_CACHE_CAPACITY = 200
    }
}

/** 把底层异常归类为稳定的 [TranslationFailure]；协程取消不在此处理，调用方需先行重新抛出。 */
internal fun Throwable.toTranslationFailure(): TranslationFailure =
    when (this) {
        is TranslationFailure -> this
        is NetworkFailure -> toTranslationFailure()
        is SocketTimeoutException, is InterruptedIOException ->
            TranslationFailure(TranslationFailureKind.Timeout, cause = this)
        is IOException -> TranslationFailure(TranslationFailureKind.Network, cause = this)
        else -> TranslationFailure(TranslationFailureKind.Unknown, cause = this)
    }

private fun NetworkFailure.toTranslationFailure(): TranslationFailure {
    val serverCode = message?.takeIf { it.startsWith("translation.") }
    val kind =
        when (statusCode) {
            null -> TranslationFailureKind.Unknown
            401 -> TranslationFailureKind.SignedOut
            429 -> TranslationFailureKind.RateLimited
            400 -> TranslationFailureKind.InvalidRequest
            409 ->
                if (serverCode == E2EE_DISABLED) TranslationFailureKind.E2eeDisabled else TranslationFailureKind.Unknown
            503 ->
                if (serverCode == DISABLED) TranslationFailureKind.Disabled else TranslationFailureKind.Upstream
            else -> TranslationFailureKind.Unknown
        }
    return TranslationFailure(kind, code = serverCode, statusCode = statusCode, cause = this)
}

private const val DISABLED = "translation.disabled"
private const val E2EE_DISABLED = "translation.e2ee_disabled"
