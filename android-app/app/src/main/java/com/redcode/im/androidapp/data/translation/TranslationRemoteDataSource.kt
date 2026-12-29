package com.redcode.im.androidapp.data.translation

interface TranslationRemoteDataSource {
    suspend fun status(token: String): TranslationStatusResponse

    suspend fun translate(token: String, text: String, source: String, target: String): TranslateResponse

    suspend fun translate(
        token: String,
        text: String,
        source: String,
        target: String,
        context: List<TranslationContextMessage>,
    ): TranslateResponse = translate(token, text, source, target)
}
