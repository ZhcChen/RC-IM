package com.redcode.im.androidapp.e2ee

import com.redcode.im.androidapp.core.model.AuthSession
import java.util.UUID
import kotlinx.coroutines.flow.StateFlow
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

data class E2eePreparedAttachment(
    val ciphertext: ByteArray,
    val part: E2eeAttachmentPart,
)

interface E2eeAttachmentCoordinator {
    suspend fun sendAttachment(
        accountId: String,
        deviceLabel: String,
        roomId: String,
        peerUserId: String?,
        parts: List<E2eeAttachmentPart>,
        text: String?,
        token: String,
    ): String

    suspend fun retryPendingAttachment(accountId: String, roomId: String, objectKeys: List<String>, token: String): String

    suspend fun hasPendingSend(accountId: String): Boolean

    suspend fun findAttachmentPart(accountId: String, messageId: String, objectKey: String): E2eeAttachmentPart?
}

interface AttachmentMessageRouter {
    /** 未纳入加密附件合同的预览仅在已确认明文模式可上传。 */
    fun allowsPlaintextThumbnail(): Boolean = false

    /**
     * 当前发送的附件是否需要 E2EE 整体加密。加密必须一次性处理完整明文（协议为单块 AEAD），
     * 无法走流式分片，调用方据此选择内存通道并限制大小。
     */
    fun encryptsUploads(): Boolean = false

    suspend fun prepareUpload(
        roomId: String,
        objectKey: String,
        name: String,
        mimeType: String,
        size: Long,
        partPosition: Int,
        plaintext: ByteArray,
    ): E2eePreparedAttachment?

    suspend fun send(
        roomId: String,
        peerUserId: String?,
        parts: List<E2eeAttachmentPart>,
        text: String?,
        retry: Boolean,
        quotedMessageId: String? = null,
        retryObjectKeys: List<String> = emptyList(),
    ): String?

    suspend fun decryptDownload(
        roomId: String,
        messageId: String,
        objectKey: String,
        ciphertext: ByteArray,
    ): ByteArray?
}

object PlaintextAttachmentMessageRouter : AttachmentMessageRouter {
    override fun allowsPlaintextThumbnail(): Boolean = true

    override suspend fun prepareUpload(
        roomId: String,
        objectKey: String,
        name: String,
        mimeType: String,
        size: Long,
        partPosition: Int,
        plaintext: ByteArray,
    ): E2eePreparedAttachment? = null

    override suspend fun send(
        roomId: String,
        peerUserId: String?,
        parts: List<E2eeAttachmentPart>,
        text: String?,
        retry: Boolean,
        quotedMessageId: String?,
        retryObjectKeys: List<String>,
    ): String? = null

    override suspend fun decryptDownload(
        roomId: String,
        messageId: String,
        objectKey: String,
        ciphertext: ByteArray,
    ): ByteArray? = null
}

class E2eeAttachmentMessageRouter(
    private val session: StateFlow<AuthSession?>,
    private val e2eeStatus: StateFlow<E2eeSessionStatus>,
    private val coordinator: E2eeAttachmentCoordinator,
    private val deviceLabel: String,
    private val crypto: E2eeAttachmentCrypto = E2eeAttachmentCrypto(),
    private val newPartKey: () -> String = { UUID.randomUUID().toString() },
) : AttachmentMessageRouter {
    override fun allowsPlaintextThumbnail(): Boolean = e2eeStatus.value == E2eeSessionStatus.Plaintext

    override fun encryptsUploads(): Boolean = e2eeStatus.value != E2eeSessionStatus.Plaintext

    override suspend fun prepareUpload(
        roomId: String,
        objectKey: String,
        name: String,
        mimeType: String,
        size: Long,
        partPosition: Int,
        plaintext: ByteArray,
    ): E2eePreparedAttachment? {
        requireActiveE2eeSession() ?: return null
        val partKey = newPartKey()
        val aad = crypto.attachmentAad(roomId, partKey, partPosition, objectKey)
        val encrypted = crypto.encrypt(plaintext, aad)
        return E2eePreparedAttachment(
            ciphertext = encrypted.ciphertext,
            part =
                E2eeAttachmentPart(
                    partKey = partKey,
                    objectKey = objectKey,
                    name = name,
                    mimeType = mimeType,
                    size = size,
                    partPosition = partPosition,
                    nonce = encrypted.nonce,
                    dek = encrypted.dek,
                ),
        )
    }

    override suspend fun send(
        roomId: String,
        peerUserId: String?,
        parts: List<E2eeAttachmentPart>,
        text: String?,
        retry: Boolean,
        quotedMessageId: String?,
        retryObjectKeys: List<String>,
    ): String? {
        val status = e2eeStatus.value
        val active = requireReadableSession(status)
        if (status == E2eeSessionStatus.Plaintext) {
            if (retry && coordinator.hasPendingSend(active.user.id)) {
                throw E2eeOutgoingMessageException(AppText.string(R.string.g4_e2ee_no_plaintext_downgrade))
            }
            return null
        }
        if (quotedMessageId != null) {
            throw E2eeOutgoingMessageException(AppText.string(R.string.g4_e2ee_quote_unsupported))
        }
        return if (retry) {
            coordinator.retryPendingAttachment(active.user.id, roomId, retryObjectKeys, active.tokens.accessToken)
        } else {
            coordinator.sendAttachment(
                active.user.id,
                deviceLabel,
                roomId,
                peerUserId,
                parts,
                text,
                active.tokens.accessToken,
            )
        }
    }

    override suspend fun decryptDownload(
        roomId: String,
        messageId: String,
        objectKey: String,
        ciphertext: ByteArray,
    ): ByteArray? {
        val status = e2eeStatus.value
        val active = requireReadableSession(status)
        val part = coordinator.findAttachmentPart(active.user.id, messageId, objectKey)
        if (part == null) {
            if (status is E2eeSessionStatus.Ready) {
                throw E2eeDirectMessageException("E2EE 附件密钥材料缺失")
            }
            return null
        }
        val aad = crypto.attachmentAad(roomId, part.partKey, part.partPosition, part.objectKey)
        return crypto.decrypt(ciphertext, aad, part.nonce, part.dek)
    }

    private fun requireActiveE2eeSession(): AuthSession? {
        val status = e2eeStatus.value
        val active = requireReadableSession(status)
        return when (status) {
            E2eeSessionStatus.Plaintext -> null
            is E2eeSessionStatus.Ready -> active
            else -> error("unreachable")
        }
    }

    private fun requireReadableSession(status: E2eeSessionStatus = e2eeStatus.value): AuthSession {
        val active = session.value ?: throw E2eeOutgoingMessageException(AppText.string(R.string.g4_e2ee_attachment_requires_login))
        when (status) {
            E2eeSessionStatus.Plaintext -> Unit
            is E2eeSessionStatus.Ready -> {
                if (status.accountId != active.user.id) {
                    throw E2eeOutgoingMessageException("E2EE 会话账号与登录态不一致")
                }
            }
            is E2eeSessionStatus.Blocked -> throw E2eeOutgoingMessageException(status.message)
            E2eeSessionStatus.SignedOut -> throw E2eeOutgoingMessageException(AppText.string(R.string.g4_e2ee_session_signed_out))
        }
        return active
    }
}
