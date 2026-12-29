package com.redcode.im.androidapp.data.polls

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import kotlinx.serialization.json.add

@Serializable
data class PollInfo(
    val id: String,
    @SerialName("room_id") val roomId: String,
    @SerialName("creator_id") val creatorId: String,
    val question: String,
    val multiple: Boolean,
    @SerialName("closed_at") val closedAt: String? = null,
)
@Serializable
data class PollOption(val id: String, val label: String, val position: Int, @SerialName("vote_count") val voteCount: Long)
@Serializable
data class PollSnapshot(
    val poll: PollInfo,
    val options: List<PollOption>,
    @SerialName("my_option_ids") val myOptionIds: List<String> = emptyList(),
)

interface PollRepository {
    val revision: StateFlow<Long>
    fun invalidate()
    suspend fun get(id: String): PollSnapshot
    suspend fun create(roomId: String, question: String, options: List<String>, multiple: Boolean): PollSnapshot
    suspend fun vote(id: String, options: List<String>)
    suspend fun clear(id: String)
    suspend fun close(id: String)
}

class HttpPollRepository(private val api: APIClient, private val session: StateFlow<AuthSession?>) : PollRepository {
    private val changes = MutableStateFlow(0L)
    override val revision: StateFlow<Long> = changes
    override fun invalidate() { changes.update { it + 1 } }
    private fun token() = session.value?.tokens?.accessToken ?: error(AppText.string(R.string.g3_session_expired))
    private fun endpoint(method: HTTPMethod, suffix: String = "") = APIEndpoint(method, "/polls$suffix")
    override suspend fun get(id: String): PollSnapshot = api.get(endpoint(HTTPMethod.GET, "/$id"), token())
    override suspend fun create(roomId: String, question: String, options: List<String>, multiple: Boolean): PollSnapshot =
        api.post(endpoint(HTTPMethod.POST), buildJsonObject {
            put("room_id", roomId); put("question", question.trim()); put("multiple", multiple)
            putJsonArray("options") { options.forEach { add(it.trim()) } }
        }, token())
    override suspend fun vote(id: String, options: List<String>) {
        api.postNoResponse(endpoint(HTTPMethod.POST, "/$id/vote"), buildJsonObject {
            putJsonArray("option_ids") { options.forEach { add(it) } }
        }, token())
        invalidate()
    }
    override suspend fun clear(id: String) {
        api.sendNoResponse(endpoint(HTTPMethod.DELETE, "/$id/vote"), token()); invalidate()
    }
    override suspend fun close(id: String) {
        api.sendNoResponse(endpoint(HTTPMethod.DELETE, "/$id"), token()); invalidate()
    }
}

fun validPollDraft(question: String, options: List<String>): Boolean =
    question.trim().let { it.isNotEmpty() && it.codePointCount(0, it.length) <= 500 } &&
        options.size in 2..12 && options.all { raw -> raw.trim().let { it.isNotEmpty() && it.codePointCount(0, it.length) <= 200 } }
