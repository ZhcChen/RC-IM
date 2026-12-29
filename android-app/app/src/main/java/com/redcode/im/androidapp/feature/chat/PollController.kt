package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.polls.PollRepository
import com.redcode.im.androidapp.data.polls.PollSnapshot
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch

/** 每张可见卡片独立持有，销毁所在 composition 的 scope 时取消，不跨会话共享选择状态。 */
class PollController(parentScope: CoroutineScope, private val repository: PollRepository, private val id: String, private val roomId: String) {
    data class State(val snapshot: PollSnapshot? = null, val selected: Set<String> = emptySet(), val loading: Boolean = true, val saving: Boolean = false, val failed: Boolean = false)
    private val jobs = SupervisorJob(parentScope.coroutineContext[Job])
    private val scope = CoroutineScope(parentScope.coroutineContext + jobs)
    private var selectionRevision = 0L
    private var selectionDirty = false
    fun close() { generation++; jobs.cancel() }
    private val mutable = MutableStateFlow(State())
    val state: StateFlow<State> = mutable
    private var generation = 0L
    init { scope.launch { repository.revision.collectLatest { refresh() } } }
    suspend fun refresh() {
        val request = ++generation
        val selectedAtStart = selectionRevision
        try {
            val poll = repository.get(id)
            require(poll.poll.id == id && poll.poll.roomId == roomId)
            if (request == generation) mutable.value = mutable.value.copy(snapshot = poll, selected = if (!selectionDirty && selectedAtStart == selectionRevision) poll.myOptionIds.toSet() else mutable.value.selected, loading = false, failed = false)
        } catch (cancelled: CancellationException) { throw cancelled
        } catch (_: Exception) {
            if (request == generation) mutable.value = mutable.value.copy(loading = false, failed = true)
        }
    }
    fun toggle(option: String) {
        val current = mutable.value
        val poll = current.snapshot ?: return
        if (current.saving || poll.poll.closedAt != null || poll.options.none { it.id == option }) return
        selectionRevision++
        selectionDirty = true
        mutable.value = current.copy(selected = if (!poll.poll.multiple) setOf(option) else current.selected.toMutableSet().apply { if (!add(option)) remove(option) })
    }
    fun act(action: String) {
        val current = mutable.value
        val poll = current.snapshot ?: return
        if (current.saving || poll.poll.closedAt != null || action == "vote" && current.selected.isEmpty()) return
        mutable.value = current.copy(saving = true, failed = false)
        val selected = current.selected.toList()
        scope.launch {
            try {
                when (action) {
                    "vote" -> repository.vote(id, selected)
                    "clear" -> repository.clear(id)
                    "close" -> repository.close(id)
                    else -> error(AppText.string(R.string.g1_poll_unknown_action))
                }
                selectionDirty = false
                refresh()
            } catch (cancelled: CancellationException) { throw cancelled
            } catch (_: Exception) { mutable.value = mutable.value.copy(failed = true)
            } finally { mutable.value = mutable.value.copy(saving = false) }
        }
    }
}
