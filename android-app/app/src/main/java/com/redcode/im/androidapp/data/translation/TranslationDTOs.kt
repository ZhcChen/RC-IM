package com.redcode.im.androidapp.data.translation

import kotlinx.serialization.Serializable

@Serializable
data class TranslationContextMessage(
    val role: String,
    val text: String,
)

@Serializable
data class TranslateRequest(
    val text: String,
    val source: String,
    val target: String,
    val context: List<TranslationContextMessage>? = null,
)

@Serializable
data class TranslateResponse(
    val text: String,
    val source: String = "",
    val target: String = "",
    val provider: String = "",
    val cached: Boolean = false,
)

@Serializable
data class TranslationStatusResponse(
    val available: Boolean = false,
    val provider: String = "",
)
