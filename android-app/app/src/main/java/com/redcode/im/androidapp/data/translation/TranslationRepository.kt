package com.redcode.im.androidapp.data.translation

interface TranslationRepository {
    /** 服务端是否可用（已启用、已配置密钥、非全局 E2EE）。查询失败抛出 [TranslationFailure]。 */
    suspend fun isAvailable(): Boolean

    /** 翻译一条文本；失败统一抛出 [TranslationFailure]。 */
    suspend fun translate(text: String, source: TranslationLanguage, target: TranslationLanguage): TranslationResult

    /** 带只读对话上下文（引用消息 / 前几条消息）的翻译；空列表与单句翻译一致。 */
    suspend fun translate(
        text: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: List<TranslationContextMessage>,
    ): TranslationResult = translate(text, source, target)
}
