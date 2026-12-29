package com.redcode.im.androidapp.feature.discover

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.ContactRelation
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.PendingDirection
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.isGroupMemberProfileRestricted
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import java.io.IOException
import com.redcode.im.androidapp.data.qr.QRRepository
import com.redcode.im.androidapp.data.qr.QrSessionStatus
import com.redcode.im.androidapp.data.qr.UserQrRepository
import com.redcode.im.androidapp.data.qr.isUserQrCodeInvalid
import com.redcode.im.androidapp.data.contacts.UserCard
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.Job
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

enum class ScanPhase {
    Scanning,
    Recognized,
    NotRecognized,
}

/** 扫码失败的分类；界面按分类显示各自的本地化文案，不再统一提示“未识别到二维码”。 */
enum class ScanErrorKind {
    /** 不是本应用的二维码 */
    InvalidQr,

    /** 服务端 403：无权限查看 */
    NoPermission,

    /** 服务端 403 + 40305：「群成员资料仅群主/管理员可见」下的同群普通成员 */
    MemberProfileRestricted,

    /** 服务端 404：用户不存在、已注销或被封禁 */
    UserNotFound,

    /** 网络不可用 / 超时等传输层失败 */
    Network,

    /** 其它服务端失败（5xx、登录过期等） */
    LoadFailed,

    /** 019 FR-023：二维码已失效（404 + 40411：令牌已重置，或旧版固定内容码过渡期已结束） */
    QrCodeExpired,
}

internal fun classifyUserCardError(error: Throwable): ScanErrorKind =
    when {
        error.isUserQrCodeInvalid() -> ScanErrorKind.QrCodeExpired
        error.isGroupMemberProfileRestricted() -> ScanErrorKind.MemberProfileRestricted
        else -> classifyUserCardTransportError(error)
    }

private fun classifyUserCardTransportError(error: Throwable): ScanErrorKind =
    when (error) {
        is NetworkFailure ->
            when (error.statusCode) {
                403 -> ScanErrorKind.NoPermission
                404 -> ScanErrorKind.UserNotFound
                null -> ScanErrorKind.Network
                else -> ScanErrorKind.LoadFailed
            }
        is IOException -> ScanErrorKind.Network
        else -> ScanErrorKind.LoadFailed
    }

data class ScannedUser(
    val contact: Contact,
    val relation: ContactRelation,
    val isFriend: Boolean = relation == ContactRelation.Friend,
    val hasPendingFriendRequest: Boolean = relation == ContactRelation.IncomingPending || relation == ContactRelation.OutgoingPending,
)

data class ScanUiState(
    val phase: ScanPhase = ScanPhase.Scanning,
    val recognizedQrId: String? = null,
    val scannedUser: ScannedUser? = null,
    val isRecognizing: Boolean = false,
    val isSendingFriendRequest: Boolean = false,
    val friendRequestSent: Boolean = false,
    val friendRequestError: String? = null,
    val torchOn: Boolean = false,
    val errorMessage: String? = null,
    /** 有值时界面优先按分类显示本地化文案；[errorMessage] 仅用于登录会话等旧路径。 */
    val errorKind: ScanErrorKind? = null,
    /** 扫到群邀请链接（011 FR-027）：由外壳转到应用内加群页。 */
    val groupInviteCode: String? = null,
)

class ScanViewModel(
    private val qrRepository: QRRepository,
    private val contactsRepository: ContactsRepository? = null,
    private val currentUserId: String = "",
    /** 019 FR-023：令牌二维码与旧码过渡（`source=qr`）；为 null 时旧码退回普通名片接口。 */
    private val userQrRepository: UserQrRepository? = null,
) : ViewModel() {
    private val _uiState = MutableStateFlow(ScanUiState())
    val uiState: StateFlow<ScanUiState> = _uiState.asStateFlow()
    private var recognitionJob: Job? = null
    private var friendRequestJob: Job? = null
    private var recognitionGeneration = 0L

    @Synchronized
    fun onDecodedText(text: String?) {
        if (_uiState.value.isRecognizing || _uiState.value.phase == ScanPhase.Recognized) return
        when (val payload = QrCodeDecoder.parse(text)) {
            is QrPayload.LoginSession -> recognizeLoginSession(payload.qrId)
            is QrPayload.User ->
                recognizeUser { repository ->
                    userQrRepository?.cardByLegacyUserId(payload.userId) ?: repository.fetchUserCard(payload.userId)
                }
            is QrPayload.UserToken ->
                recognizeUser { _ ->
                    val qr = userQrRepository ?: error(AppText.string(R.string.g1_scan_cannot_load_profile))
                    qr.cardByToken(payload.token)
                }
            is QrPayload.GroupInvite ->
                _uiState.value = ScanUiState(phase = ScanPhase.Recognized, groupInviteCode = payload.code, torchOn = _uiState.value.torchOn)
            QrPayload.Invalid -> {
                _uiState.value =
                    ScanUiState(
                        phase = ScanPhase.NotRecognized,
                        torchOn = _uiState.value.torchOn,
                        errorKind = ScanErrorKind.InvalidQr,
                    )
            }
        }
    }

    fun onDecodeFailure(message: String? = null, kind: ScanErrorKind? = null) {
        _uiState.value =
            ScanUiState(
                phase = ScanPhase.NotRecognized,
                errorMessage = message,
                errorKind = kind ?: if (message == null) ScanErrorKind.InvalidQr else null,
            )
    }

    fun setTorchOn(enabled: Boolean) {
        _uiState.update { it.copy(torchOn = enabled) }
    }

    fun sendFriendRequest() {
        val scannedUser = _uiState.value.scannedUser ?: return
        if (scannedUser.isFriend || scannedUser.hasPendingFriendRequest || _uiState.value.isSendingFriendRequest) return
        val repository = contactsRepository ?: run {
            _uiState.update { it.copy(friendRequestError = AppText.string(R.string.g1_scan_cannot_send_friend_request)) }
            return
        }
        friendRequestJob = viewModelScope.launch {
            _uiState.update { it.copy(isSendingFriendRequest = true, friendRequestError = null) }
            runCatchingCancellable {
                repository.sendFriendRequest(scannedUser.contact.userId)
            }.onSuccess {
                _uiState.update {
                    it.copy(
                        isSendingFriendRequest = false,
                        friendRequestSent = true,
                        scannedUser = it.scannedUser?.copy(hasPendingFriendRequest = true),
                    )
                }
            }.onFailure { error ->
                if (error is CancellationException) throw error
                _uiState.update {
                    it.copy(
                        isSendingFriendRequest = false,
                        friendRequestError = localizeServerError(error) ?: AppText.string(R.string.g1_scan_send_friend_request_failed),
                    )
                }
            }
        }
    }

    fun reset() {
        recognitionGeneration += 1
        recognitionJob?.cancel()
        recognitionJob = null
        friendRequestJob?.cancel()
        friendRequestJob = null
        _uiState.value = ScanUiState()
    }

    private fun recognizeLoginSession(qrId: String) {
        val generation = ++recognitionGeneration
        _uiState.update { it.copy(isRecognizing = true, errorMessage = null) }
        recognitionJob = viewModelScope.launch {
            runCatchingCancellable { qrRepository.sessionStatus(qrId) }
                .onSuccess { status ->
                    if (generation != recognitionGeneration) return@onSuccess
                    when (status.status) {
                        QrSessionStatus.Pending ->
                            _uiState.value =
                                ScanUiState(
                                    phase = ScanPhase.Recognized,
                                    recognizedQrId = qrId,
                                )
                        QrSessionStatus.Confirmed -> onDecodeFailure(AppText.string(R.string.g1_scan_login_request_handled))
                        QrSessionStatus.Cancelled -> onDecodeFailure(AppText.string(R.string.g1_scan_login_request_cancelled))
                        QrSessionStatus.Expired -> onDecodeFailure(AppText.string(R.string.g1_scan_login_qr_expired))
                        QrSessionStatus.Unknown -> onDecodeFailure(AppText.string(R.string.g1_scan_login_status_unrecognized))
                    }
                }
                .onFailure { error ->
                    if (error is CancellationException) throw error
                    if (generation == recognitionGeneration) onDecodeFailure(localizeServerError(error) ?: AppText.string(R.string.g1_scan_recognize_failed_retry))
                }
        }
    }

    private fun recognizeUser(loadCard: suspend (ContactsRepository) -> UserCard) {
        val generation = ++recognitionGeneration
        _uiState.update { it.copy(isRecognizing = true, errorMessage = null, errorKind = null) }
        recognitionJob = viewModelScope.launch {
            runCatchingCancellable {
                val repository = contactsRepository ?: error(AppText.string(R.string.g1_scan_cannot_load_profile))
                val card = loadCard(repository)
                val relation =
                    when {
                        card.isSelf || (currentUserId.isNotBlank() && card.contact.userId == currentUserId) -> ContactRelation.Self
                        card.isFriend -> ContactRelation.Friend
                        card.pendingDirection == PendingDirection.Incoming -> ContactRelation.IncomingPending
                        card.pendingDirection == PendingDirection.Outgoing -> ContactRelation.OutgoingPending
                        else -> ContactRelation.None
                    }
                ScannedUser(contact = card.contact, relation = relation)
            }.onSuccess { scannedUser ->
                if (generation != recognitionGeneration) return@onSuccess
                _uiState.value =
                    ScanUiState(
                        phase = ScanPhase.Recognized,
                        scannedUser = scannedUser,
                        friendRequestSent = scannedUser.relation == ContactRelation.OutgoingPending,
                    )
            }.onFailure { error ->
                if (error is CancellationException) throw error
                if (generation == recognitionGeneration) onDecodeFailure(kind = classifyUserCardError(error))
            }
        }
    }
}
