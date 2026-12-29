package com.redcode.im.androidapp.persistence

import androidx.room.Entity
import androidx.room.Index
import androidx.room.PrimaryKey
import com.redcode.im.androidapp.core.model.Contact

@Entity(
    tableName = "contacts",
    indices = [Index(value = ["accountName"]), Index(value = ["displayName"])],
)
data class ContactEntity(
    @PrimaryKey val userId: String,
    val accountName: String,
    val displayName: String,
    val avatarUrl: String?,
    val avatarObjectKey: String? = null,
    /** v16（019）：对方已注销。 */
    val accountDeleted: Boolean = false,
    /** v18：好友备注（冷启动先从本地恢复，refreshContacts 成功后以远端为准）。 */
    val remark: String? = null,
) {
    fun toDomain(): Contact =
        Contact(
            userId = userId,
            accountName = accountName,
            displayName = displayName,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            remark = remark,
            accountDeleted = accountDeleted,
        )

    companion object {
        fun fromDomain(contact: Contact): ContactEntity =
            ContactEntity(
                userId = contact.userId,
                accountName = contact.accountName,
                displayName = contact.displayName,
                avatarUrl = contact.avatarUrl,
                avatarObjectKey = contact.avatarObjectKey,
                accountDeleted = contact.accountDeleted,
                remark = contact.remark?.trim()?.takeIf { it.isNotEmpty() },
            )
    }
}
