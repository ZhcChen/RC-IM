package com.redcode.im.androidapp.data.chat

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/**
 * 会话输入草稿的本机持久化（只存文字；引用回复、编辑中的状态不落盘）。
 * 口径对齐 iOS `ChatDraftStore`：按账号 + 会话隔离，空白草稿等同清除，退出登录清掉该账号的全部草稿。
 */
interface ChatDraftStore {
    /**
     * 声明该账号重新在线：撤销此前 [clearAccount] / [clearAll] 对它的写入封锁。聊天页打开时调用。
     * 清理之后迟到的写入（页面关闭补写）在存储内部与清理同一把锁，被直接丢弃，不会把刚清掉的草稿写回。
     */
    suspend fun activate(userId: String)

    suspend fun draft(userId: String, roomId: String): String?

    /** 写入草稿；空白等同 [clear]。过长的草稿只保留前 [MAX_DRAFT_CHARS] 个字符。 */
    suspend fun setDraft(userId: String, roomId: String, text: String)

    suspend fun clear(userId: String, roomId: String)

    /** 该账号的全部草稿（roomId → 正文）。 */
    suspend fun drafts(userId: String): Map<String, String>

    /** 删除某账号的全部草稿（退出登录 / 会话结束）。 */
    suspend fun clearAccount(userId: String)

    /** 删除本机所有账号的草稿（手动退出登录时的兜底）。 */
    suspend fun clearAll()

    companion object {
        const val MAX_DRAFT_CHARS = 20_000

        /** 空白（含只有换行）视为没有草稿。 */
        fun normalize(text: String): String? = text.takeIf { it.isNotBlank() }?.let(::truncateByCodePoints)

        /** 按码点截断，不会把代理对（emoji 等）从中间切开。 */
        fun truncateByCodePoints(text: String, max: Int = MAX_DRAFT_CHARS): String =
            if (text.codePointCount(0, text.length) <= max) text else text.substring(0, text.offsetByCodePoints(0, max))
    }
}

/**
 * 写入许可（只在内存，随进程）：[clearAccount] 之后该账号被封锁直到 [activate]；[clearAll] 之后所有账号被封锁，
 * 直到各自 [activate]。检查与写入必须在调用方的同一把锁内完成。
 */
internal class DraftWriteGate {
    private val closed = mutableSetOf<String>()
    private val open = mutableSetOf<String>()
    private var closedAll = false

    fun allows(userId: String) = userId !in closed && (!closedAll || userId in open)

    fun activate(userId: String) {
        closed -= userId
        open += userId
    }

    fun closeAccount(userId: String) {
        closed += userId
        open -= userId
    }

    fun closeAll() {
        closedAll = true
        open.clear()
    }
}

/** 未配置持久化（单测、预览）时使用：进程内存，不落盘。 */
class InMemoryChatDraftStore : ChatDraftStore {
    private val mutex = Mutex()
    private val values = mutableMapOf<Pair<String, String>, String>()
    private val gate = DraftWriteGate()

    override suspend fun activate(userId: String) {
        mutex.withLock { gate.activate(userId) }
    }

    override suspend fun draft(userId: String, roomId: String): String? = mutex.withLock { values[userId to roomId] }

    override suspend fun setDraft(userId: String, roomId: String, text: String) {
        if (userId.isBlank() || roomId.isBlank()) return
        val normalized = ChatDraftStore.normalize(text)
        mutex.withLock {
            if (!gate.allows(userId)) return
            if (normalized == null) values.remove(userId to roomId) else values[userId to roomId] = normalized
        }
    }

    override suspend fun clear(userId: String, roomId: String) {
        mutex.withLock { values.remove(userId to roomId) }
    }

    override suspend fun drafts(userId: String): Map<String, String> =
        mutex.withLock { values.filterKeys { it.first == userId }.mapKeys { it.key.second } }

    override suspend fun clearAccount(userId: String) {
        mutex.withLock {
            gate.closeAccount(userId)
            values.keys.removeAll { it.first == userId }
        }
    }

    override suspend fun clearAll() {
        mutex.withLock {
            gate.closeAll()
            values.clear()
        }
    }
}

private val Context.redCodeChatDrafts by preferencesDataStore(name = "redcode_chat_drafts")

/**
 * DataStore Preferences 实现：独立文件 `redcode_chat_drafts`（不与设置混写，退出登录可整体清空）。
 * 键 `redcode.android.chat.draft.v1.<userId>.<roomId>`，前缀按账号隔离。
 */
class DataStoreChatDraftStore internal constructor(
    private val dataStore: DataStore<Preferences>,
) : ChatDraftStore {
    constructor(context: Context) : this(context.applicationContext.redCodeChatDrafts)

    // 写入许可检查与 DataStore 写入放在同一把锁里，清理与迟到的补写不会交错。
    private val mutex = Mutex()
    private val gate = DraftWriteGate()

    override suspend fun activate(userId: String) {
        mutex.withLock { gate.activate(userId) }
    }

    override suspend fun draft(userId: String, roomId: String): String? {
        if (userId.isBlank() || roomId.isBlank()) return null
        return dataStore.data.first()[key(userId, roomId)]?.let(ChatDraftStore::normalize)
    }

    override suspend fun setDraft(userId: String, roomId: String, text: String) {
        if (userId.isBlank() || roomId.isBlank()) return
        val normalized = ChatDraftStore.normalize(text)
        mutex.withLock {
            if (!gate.allows(userId)) return
            dataStore.edit { preferences ->
                if (normalized == null) preferences.remove(key(userId, roomId)) else preferences[key(userId, roomId)] = normalized
            }
        }
    }

    override suspend fun clear(userId: String, roomId: String) {
        if (userId.isBlank() || roomId.isBlank()) return
        dataStore.edit { it.remove(key(userId, roomId)) }
    }

    override suspend fun drafts(userId: String): Map<String, String> {
        if (userId.isBlank()) return emptyMap()
        val prefix = accountPrefix(userId)
        return dataStore.data.first().asMap().entries
            .filter { it.key.name.startsWith(prefix) }
            .mapNotNull { (key, value) -> (value as? String)?.let { key.name.removePrefix(prefix) to it } }
            .toMap()
    }

    override suspend fun clearAccount(userId: String) {
        if (userId.isBlank()) return
        val prefix = accountPrefix(userId)
        mutex.withLock {
            gate.closeAccount(userId)
            dataStore.edit { preferences ->
                preferences.asMap().keys.filter { it.name.startsWith(prefix) }.forEach { preferences.remove(it) }
            }
        }
    }

    override suspend fun clearAll() {
        mutex.withLock {
            gate.closeAll()
            dataStore.edit { it.clear() }
        }
    }

    private fun key(userId: String, roomId: String) = stringPreferencesKey(accountPrefix(userId) + roomId)

    private fun accountPrefix(userId: String) = "$KEY_PREFIX$userId."

    companion object {
        const val KEY_PREFIX = "redcode.android.chat.draft.v1."
    }
}
