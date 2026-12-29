package com.redcode.im.androidapp.data.uploads

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class BackendUploadPolicy(
    val version: String = "",
    @SerialName("max_total_size_mb")
    val maxTotalSizeMb: Int = 0,
    @SerialName("max_attachments_per_message")
    val maxAttachmentsPerMessage: Int = 0,
    @SerialName("max_size_mb_by_part_type")
    val maxSizeMbByPartType: BackendPartTypeLimits = BackendPartTypeLimits(),
    @SerialName("mime_by_part_type")
    val mimeByPartType: BackendPartTypeMimes = BackendPartTypeMimes(),
    @SerialName("mime_whitelist")
    val mimeWhitelist: List<String> = emptyList(),
    @SerialName("audio_only")
    val audioOnly: BackendAudioOnlyPolicy = BackendAudioOnlyPolicy(),
) {
    fun toDomain(): UploadPolicy =
        UploadPolicy(
            version = version,
            maxTotalSizeMb = maxTotalSizeMb,
            maxAttachmentsPerMessage = maxAttachmentsPerMessage,
            maxSizeMbByPartType =
                mapOf(
                    "image" to maxSizeMbByPartType.image,
                    "video" to maxSizeMbByPartType.video,
                    "audio" to maxSizeMbByPartType.audio,
                    "file" to maxSizeMbByPartType.file,
                ),
            mimeByPartType =
                mapOf(
                    "image" to mimeByPartType.image,
                    "video" to mimeByPartType.video,
                    "audio" to mimeByPartType.audio,
                    "file" to mimeByPartType.file,
                ),
            mimeWhitelist = mimeWhitelist,
            audioOnly =
                AudioOnlyPolicy(
                    enabled = audioOnly.enabled,
                    forceSingleAttachment = audioOnly.forceSingleAttachment,
                    allowText = audioOnly.allowText,
                ),
        )
}

@Serializable
data class BackendPartTypeLimits(
    val image: Int = 0,
    val video: Int = 0,
    val audio: Int = 0,
    val file: Int = 0,
)

@Serializable
data class BackendPartTypeMimes(
    val image: List<String> = emptyList(),
    val video: List<String> = emptyList(),
    val audio: List<String> = emptyList(),
    val file: List<String> = emptyList(),
)

@Serializable
data class BackendAudioOnlyPolicy(
    val enabled: Boolean = false,
    @SerialName("force_single_attachment")
    val forceSingleAttachment: Boolean = false,
    @SerialName("allow_text")
    val allowText: Boolean = false,
)
