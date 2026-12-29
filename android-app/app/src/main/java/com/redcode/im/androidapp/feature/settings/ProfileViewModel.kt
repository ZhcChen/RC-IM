package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.profile.ProfileSignatureRepository
import com.redcode.im.androidapp.data.profile.ProfileSignatureRules
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.CancellationException
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class ProfileFormState(
    val isReadingAvatar: Boolean = false,
    val pendingAvatar: ByteArray? = null,
    val nickname: String = "",
    val originalNickname: String = "",
    /** 019 FR-022：个人简介草稿与服务端值（[signatureLoaded] 为 false 时尚未读到，不允许保存简介）。 */
    val signature: String = "",
    val originalSignature: String = "",
    val signatureLoaded: Boolean = false,
    val isSaving: Boolean = false,
    val isUploadingAvatar: Boolean = false,
    val errorMessage: String? = null,
    val savedMessage: String? = null,
)

data class ProfileUiState(
    val isReadingAvatar: Boolean = false,
    val pendingAvatar: ByteArray? = null,
    val user: AuthUser? = null,
    val nickname: String = "",
    val signature: String = "",
    /** 是否显示简介编辑（有简介仓库且已读到当前值）。 */
    val signatureEditable: Boolean = false,
    val isSaving: Boolean = false,
    val isUploadingAvatar: Boolean = false,
    val canSave: Boolean = false,
    val errorMessage: String? = null,
    val savedMessage: String? = null,
)

class ProfileViewModel(
    private val authRepository: AuthRepository,
    private val signatureRepository: ProfileSignatureRepository? = null,
) : ViewModel() {
    private val form = MutableStateFlow(ProfileFormState())

    val uiState: StateFlow<ProfileUiState> =
        combine(authRepository.session, form) { session, currentForm ->
            val user = session?.user
            val nickname =
                if (currentForm.originalNickname.isEmpty() && currentForm.nickname.isEmpty()) {
                    user?.displayName.orEmpty()
                } else {
                    currentForm.nickname
                }
            val original = currentForm.originalNickname.ifEmpty { user?.displayName.orEmpty() }
            val nicknameDirty = nickname.trim().isNotEmpty() && nickname.trim() != original
            val signatureDirty = signatureDirty(currentForm)
            ProfileUiState(
                isReadingAvatar = currentForm.isReadingAvatar,
                pendingAvatar = currentForm.pendingAvatar,
                user = user,
                nickname = nickname,
                signature = currentForm.signature,
                signatureEditable = signatureRepository != null && currentForm.signatureLoaded,
                isSaving = currentForm.isSaving,
                isUploadingAvatar = currentForm.isUploadingAvatar,
                canSave =
                    nickname.trim().isNotEmpty() &&
                        (nicknameDirty || signatureDirty) &&
                        ProfileSignatureRules.isValid(currentForm.signature) &&
                        !currentForm.isSaving,
                errorMessage = currentForm.errorMessage,
                savedMessage = currentForm.savedMessage,
            )
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), ProfileUiState())

    init {
        val initialNickname = authRepository.session.value?.user?.displayName.orEmpty()
        form.value = ProfileFormState(nickname = initialNickname, originalNickname = initialNickname)
    }

    private fun signatureDirty(state: ProfileFormState): Boolean =
        state.signatureLoaded && ProfileSignatureRules.normalized(state.signature) != ProfileSignatureRules.normalized(state.originalSignature)

    /** 打开编辑页时读一次当前简介；失败时不显示简介编辑（避免用空值覆盖服务端简介）。 */
    fun loadSignature() {
        val repository = signatureRepository ?: return
        viewModelScope.launch {
            runCatchingCancellable { repository.load().orEmpty() }
                .onSuccess { value ->
                    form.update {
                        if (it.signatureLoaded && signatureDirty(it)) it
                        else it.copy(signature = value, originalSignature = value, signatureLoaded = true)
                    }
                }
                .onFailure { if (it is CancellationException) throw it }
        }
    }

    /** 简介输入：按 code point 截到 70 字（首尾空白不计）。 */
    fun onSignatureChange(value: String) {
        form.update { it.copy(signature = ProfileSignatureRules.clampInput(value), errorMessage = null, savedMessage = null) }
    }

    fun onNicknameChange(value: String) {
        if (value.length > 50) return
        form.update { it.copy(nickname = value, errorMessage = null, savedMessage = null) }
    }

    fun save() {
        val current = form.value
        val nickname = current.nickname.trim()
        if (current.isSaving) return
        if (nickname.isBlank()) {
            form.update { it.copy(errorMessage = AppText.string(R.string.g2_nickname_empty), savedMessage = null) }
            return
        }
        if (!ProfileSignatureRules.isValid(current.signature)) {
            form.update { it.copy(errorMessage = AppText.string(R.string.v4_019p_bio_too_long, ProfileSignatureRules.MAX_CHARS), savedMessage = null) }
            return
        }
        val originalNickname = current.originalNickname.ifEmpty { authRepository.session.value?.user?.displayName.orEmpty() }
        val saveNickname = nickname != originalNickname
        val saveSignature = signatureRepository != null && signatureDirty(current)
        if (!saveNickname && !saveSignature) return
        form.update { it.copy(isSaving = true, errorMessage = null, savedMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                if (saveNickname) {
                    authRepository.updateProfile(nickname)
                    form.update { it.copy(nickname = nickname, originalNickname = nickname) }
                }
                if (saveSignature) {
                    val stored = signatureRepository?.save(current.signature).orEmpty()
                    form.update { it.copy(signature = stored, originalSignature = stored) }
                }
            }
                .onSuccess {
                    form.update {
                        it.copy(
                            isSaving = false,
                            savedMessage = AppText.string(R.string.g2_profile_saved),
                        )
                    }
                }
                .onFailure { error ->
                    if (error is CancellationException) throw error
                    form.update {
                        it.copy(
                            isSaving = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_profile_save_failed),
                        )
                    }
                }
        }
    }

    fun prepareAvatar(readPayload: suspend () -> ByteArray, errorMessage: String) {
        if (form.value.isReadingAvatar || form.value.isUploadingAvatar) return
        form.update { it.copy(isReadingAvatar = true, pendingAvatar = null, errorMessage = null, savedMessage = null) }
        viewModelScope.launch {
            try {
                val bytes = readPayload()
                form.update { it.copy(pendingAvatar = bytes) }
            } catch (error: CancellationException) {
                throw error
            } catch (_: Exception) {
                showAvatarError(errorMessage)
            } finally {
                form.update { it.copy(isReadingAvatar = false) }
            }
        }
    }

    fun previewAvatar(bytes: ByteArray) {
        if (form.value.isReadingAvatar || form.value.isUploadingAvatar) return
        form.update { it.copy(pendingAvatar = bytes, errorMessage = null, savedMessage = null) }
    }

    fun cancelAvatar() {
        if (form.value.isUploadingAvatar) return
        form.update { it.copy(pendingAvatar = null, errorMessage = null) }
    }

    fun confirmAvatar() {
        val bytes = form.value.pendingAvatar ?: return
        updateAvatar(bytes, "image/jpeg")
    }

    fun updateAvatar(bytes: ByteArray, contentType: String) {
        if (form.value.isReadingAvatar || form.value.isUploadingAvatar) return
        form.update { it.copy(isUploadingAvatar = true, errorMessage = null, savedMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { authRepository.updateAvatar(bytes, contentType) }
                .onSuccess {
                    form.update {
                        it.copy(
                            isUploadingAvatar = false,
                            pendingAvatar = null,
                            savedMessage = AppText.string(R.string.g2_avatar_updated),
                        )
                    }
                }
                .onFailure { error ->
                    if (error is CancellationException) throw error
                    form.update {
                        it.copy(
                            isUploadingAvatar = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_avatar_upload_failed),
                        )
                    }
                }
        }
    }

    fun showAvatarError(message: String) {
        form.update { it.copy(errorMessage = message, savedMessage = null) }
    }
}
