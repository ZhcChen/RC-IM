package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage

internal fun ChatMessage.withAttachmentLocalPath(key: String, localPath: String): ChatMessage =
    copy(
        parts =
            parts.map { part ->
                val attachment = part.attachment
                when {
                    attachment?.key == key -> part.copy(attachment = attachment.copy(localPath = localPath))
                    attachment?.thumbnailKey == key -> part.copy(attachment = attachment.copy(thumbnailLocalPath = localPath))
                    else -> part
                }
            },
    )

internal fun ChatMessage.withAttachmentThumbnailLocalPath(key: String, localPath: String): ChatMessage =
    copy(
        parts =
            parts.map { part ->
                val attachment = part.attachment
                if (attachment?.thumbnailKey == key) {
                    part.copy(attachment = attachment.copy(thumbnailLocalPath = localPath))
                } else {
                    part
                }
            },
    )

internal fun ChatMessage.withAttachmentLocalPathsFrom(source: ChatMessage?): ChatMessage {
    if (source == null) return this
    val localPathsByKey =
        source.parts
            .mapNotNull { it.attachment }
            .mapNotNull { attachment ->
                val localPath = attachment.localPath?.takeIf { it.isNotBlank() } ?: return@mapNotNull null
                attachment.key to localPath
            }
            .toMap()
    val thumbnailLocalPathsByKey =
        source.parts
            .mapNotNull { it.attachment }
            .mapNotNull { attachment ->
                val localPath = attachment.thumbnailLocalPath?.takeIf { it.isNotBlank() } ?: return@mapNotNull null
                attachment.thumbnailKey to localPath
            }
            .toMap()
    if (localPathsByKey.isEmpty() && thumbnailLocalPathsByKey.isEmpty()) return this
    return copy(
        parts =
            parts.map { part ->
                val attachment = part.attachment ?: return@map part
                val localPath = attachment.key.let(localPathsByKey::get)
                val thumbnailLocalPath =
                    attachment.thumbnailKey
                        ?.takeIf { it.isNotBlank() }
                        ?.let(thumbnailLocalPathsByKey::get)
                if (localPath != null || thumbnailLocalPath != null) {
                    part.copy(
                        attachment =
                            attachment.copy(
                                localPath = localPath ?: attachment.localPath,
                                thumbnailLocalPath = thumbnailLocalPath ?: attachment.thumbnailLocalPath,
                            ),
                    )
                } else {
                    part
                }
            },
    )
}
