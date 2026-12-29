package com.redcode.im.androidapp.persistence

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query
import androidx.room.Transaction
import kotlinx.coroutines.flow.Flow

@Dao
interface ContactDao {
    @Query("SELECT * FROM contacts")
    suspend fun findAll(): List<ContactEntity>

    @Query("SELECT * FROM contacts ORDER BY displayName COLLATE NOCASE ASC, accountName COLLATE NOCASE ASC")
    fun observeContacts(): Flow<List<ContactEntity>>

    @Query(
        """
        SELECT * FROM contacts
        WHERE accountName LIKE '%' || :query || '%'
           OR displayName LIKE '%' || :query || '%'
        ORDER BY displayName COLLATE NOCASE ASC, accountName COLLATE NOCASE ASC
        """,
    )
    suspend fun search(query: String): List<ContactEntity>

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsert(contact: ContactEntity)

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertAll(contacts: List<ContactEntity>)

    @Query("DELETE FROM contacts WHERE userId = :userId")
    suspend fun remove(userId: String)

    @Query("DELETE FROM contacts WHERE userId IN (:userIds)")
    suspend fun removeAll(userIds: List<String>)

    @Query("DELETE FROM contacts")
    suspend fun clear()

    @Transaction
    suspend fun replaceAll(contacts: List<ContactEntity>) {
        clear()
        upsertAll(contacts)
    }

    @Transaction
    suspend fun syncContacts(contacts: List<ContactEntity>) {
        val current = findAll().associateBy { it.userId }
        val nextIds = contacts.map { it.userId }.toSet()
        val removedIds = (current.keys - nextIds).toList()
        val nextById = contacts.associateBy { it.userId }
        val changed = nextById.filter { (userId, next) -> current[userId] != next }
        if (removedIds.isNotEmpty()) {
            removeAll(removedIds)
        }
        if (changed.isNotEmpty()) {
            upsertAll(changed.values.toList())
        }
    }
}
