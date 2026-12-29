package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.v4.GlobalSearchLocalData
import com.redcode.im.androidapp.feature.chat.v4.GlobalSearchPerson
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchSegment
import com.redcode.im.androidapp.feature.chat.v4.V4_GLOBAL_SEARCH_DEBOUNCE_MILLIS
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchChats
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchKeyword
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchPeople
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchPeopleKeyword
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchShouldSearchUsers
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchUsernames
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

data class GlobalSearchUiState(
    val query: String = "",
    /** 用户点选的分段；null 为自动（见 `v4GlobalSearchEffectiveSegment`：默认“聊天”，为空时落到第一个有结果的分段）。 */
    val segment: V4GlobalSearchSegment? = null,
    val trendingKeywords: List<TrendingKeyword> = emptyList(),
    /** 聊天段（本机，随输入即时）。 */
    val chats: List<ChatSummary> = emptyList(),
    /** 联系人与群成员（本机，随输入即时）。 */
    val people: List<GlobalSearchPerson> = emptyList(),
    /** @用户名（`GET /users/search`，防抖后）。 */
    val usernames: List<GlobalSearchPerson> = emptyList(),
    /** 消息（服务端全局搜索，防抖后）。 */
    val results: List<GlobalMessageSearchResult> = emptyList(),
    val isLoadingSuggestions: Boolean = false,
    /** 消息搜索进行中。 */
    val isSearching: Boolean = false,
    val isSearchingUsers: Boolean = false,
    /** 当前关键词的服务端搜索（消息 + 用户名）已完成。 */
    val hasSearched: Boolean = false,
    /** 消息搜索失败。 */
    val errorMessage: String? = null,
)

/**
 * 全局搜索（011 T047）：分段“聊天 / 联系人（含群成员与 @用户名）/ 消息”，边输边搜。
 * 本机分段每次输入立即重算；服务端（消息、`/users/search`）停顿 [debounceMillis] 后发起，新关键词或清空时取消上一次，
 * 并用代次丢弃晚到的旧结果。键盘搜索键（[search]）跳过防抖立即搜索。
 */
class GlobalSearchViewModel(
    private val chatRepository: ChatRepository,
    private val searchUsers: (suspend (String) -> List<Contact>)? = null,
    private val localData: () -> GlobalSearchLocalData = { GlobalSearchLocalData() },
    private val debounceMillis: Long = V4_GLOBAL_SEARCH_DEBOUNCE_MILLIS,
) : ViewModel() {
    private val _uiState = MutableStateFlow(GlobalSearchUiState())
    val uiState: StateFlow<GlobalSearchUiState> = _uiState.asStateFlow()

    private var remoteJob: Job? = null
    private var generation = 0L
    private var searchedKeyword: String? = null

    init {
        loadTrending()
    }

    fun onQueryChange(value: String) {
        val normalized = value.take(MAX_QUERY_LENGTH)
        val keyword = v4GlobalSearchKeyword(normalized)
        val keywordChanged = keyword != v4GlobalSearchKeyword(_uiState.value.query)
        val local = localData()
        _uiState.update {
            it.copy(
                query = normalized,
                // 原型：输入变化回到默认分段。
                segment = if (keywordChanged) null else it.segment,
                chats = v4GlobalSearchChats(normalized, local),
                people = v4GlobalSearchPeople(normalized, local),
            )
        }
        if (!keywordChanged) return
        remoteJob?.cancel()
        val token = ++generation
        searchedKeyword = null
        if (keyword.isEmpty()) {
            _uiState.update { it.copy(usernames = emptyList(), results = emptyList(), isSearching = false, isSearchingUsers = false, hasSearched = false, errorMessage = null) }
            return
        }
        // 旧关键词的服务端结果不再有效；新结果出来前显示加载态。
        _uiState.update { it.copy(usernames = emptyList(), results = emptyList(), isSearching = false, isSearchingUsers = false, hasSearched = false, errorMessage = null) }
        remoteJob =
            viewModelScope.launch {
                delay(debounceMillis)
                runRemote(token, keyword)
            }
    }

    /** 键盘搜索键 / 重试：跳过防抖立即搜索当前关键词。 */
    fun search() {
        val keyword = v4GlobalSearchKeyword(_uiState.value.query)
        if (keyword.isEmpty()) return
        if (searchedKeyword == keyword && _uiState.value.errorMessage == null) return
        remoteJob?.cancel()
        val token = ++generation
        remoteJob = viewModelScope.launch { runRemote(token, keyword) }
    }

    fun selectSegment(segment: V4GlobalSearchSegment) {
        _uiState.update { it.copy(segment = segment) }
    }

    /** 常用关键词：按消息搜索，直接落到“消息”分段。 */
    fun useSuggestion(value: String) {
        onQueryChange(value)
        selectSegment(V4GlobalSearchSegment.Messages)
        search()
    }

    fun clear() {
        remoteJob?.cancel()
        generation++
        searchedKeyword = null
        _uiState.value = GlobalSearchUiState(trendingKeywords = _uiState.value.trendingKeywords)
        loadTrending()
    }

    private suspend fun runRemote(token: Long, keyword: String) {
        val withUsers = searchUsers != null && v4GlobalSearchShouldSearchUsers(keyword)
        searchedKeyword = keyword
        _uiState.update { it.copy(isSearching = true, isSearchingUsers = withUsers, errorMessage = null) }
        coroutineScope {
            launch {
                try {
                    val results = chatRepository.searchMessagesGlobal(keyword)
                    if (token == generation) _uiState.update { it.copy(results = results, isSearching = false) }
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    if (token == generation) {
                        searchedKeyword = null
                        _uiState.update {
                            it.copy(
                                isSearching = false,
                                errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_search_failed_retry),
                            )
                        }
                    }
                }
            }
            if (withUsers) {
                launch {
                    val found =
                        try {
                            searchUsers!!.invoke(v4GlobalSearchPeopleKeyword(keyword))
                        } catch (cancelled: CancellationException) {
                            throw cancelled
                        } catch (_: Exception) {
                            emptyList()
                        }
                    if (token == generation) {
                        _uiState.update {
                            it.copy(usernames = v4GlobalSearchUsernames(found, it.people, localData().currentUserId), isSearchingUsers = false)
                        }
                    }
                }
            }
        }
        if (token == generation) _uiState.update { it.copy(hasSearched = true) }
    }

    private fun loadTrending() {
        _uiState.update { it.copy(isLoadingSuggestions = true) }
        viewModelScope.launch {
            runCatchingCancellable { chatRepository.fetchTrendingKeywords() }
                .onSuccess { keywords ->
                    _uiState.update { it.copy(trendingKeywords = keywords, isLoadingSuggestions = false) }
                }
                .onFailure {
                    _uiState.update { it.copy(isLoadingSuggestions = false) }
                }
        }
    }

    private companion object {
        const val MAX_QUERY_LENGTH = 200
    }
}
