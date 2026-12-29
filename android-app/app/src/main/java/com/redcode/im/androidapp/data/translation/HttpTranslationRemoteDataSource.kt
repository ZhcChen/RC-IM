package com.redcode.im.androidapp.data.translation

import com.redcode.im.androidapp.network.APIClient

class HttpTranslationRemoteDataSource(
    private val apiClient: APIClient,
) : TranslationRemoteDataSource {
    override suspend fun status(token: String): TranslationStatusResponse =
        apiClient.get(TranslationAPIEndpoint.status, bearerToken = token)

    override suspend fun translate(token: String, text: String, source: String, target: String): TranslateResponse =
        translate(token, text, source, target, emptyList())

    override suspend fun translate(
        token: String,
        text: String,
        source: String,
        target: String,
        context: List<TranslationContextMessage>,
    ): TranslateResponse =
        apiClient.post<TranslateRequest, TranslateResponse>(
            TranslationAPIEndpoint.translate,
            TranslateRequest(
                text = text,
                source = source,
                target = target,
                context = context.takeIf { it.isNotEmpty() },
            ),
            bearerToken = token,
        )
}
