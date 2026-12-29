package com.redcode.im.androidapp.feature.settings

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R

// v4 编辑资料页（原型 `profile/edit`，011 T031）的纯显示逻辑：保存条件、校验与上传仍由 ProfileViewModel 决定。

/** 昵称上限与 [ProfileViewModel.onNicknameChange] 一致。 */
const val V4ProfileNicknameMax = 50

/** 昵称计数（原型 `pf-name-n`：`n/50`），按 v3 的字符长度计。 */
fun v4ProfileNicknameCounter(nickname: String): String = "${nickname.length}/$V4ProfileNicknameMax"

/** 头像显示名：输入中的昵称为空时用账号显示名。 */
fun v4ProfileAvatarName(nickname: String, displayName: String): String = nickname.ifBlank { displayName }

/** 顶栏“保存”文案：保存中显示“正在保存”。 */
@StringRes
fun v4ProfileSaveLabel(isSaving: Boolean): Int = if (isSaving) R.string.saving else R.string.save

/** 正在读取或上传头像时禁用“更换头像”并显示加载圈。 */
fun v4ProfileAvatarBusy(state: ProfileUiState): Boolean = state.isReadingAvatar || state.isUploadingAvatar

/** 头像确认弹窗主按钮文案。 */
@StringRes
fun v4ProfileAvatarConfirmLabel(isUploading: Boolean): Int = if (isUploading) R.string.uploading else R.string.avatar_confirm_upload

/** 页面里的提示：有待确认头像时错误改在弹窗里显示。 */
fun v4ProfilePageError(state: ProfileUiState): String? = state.errorMessage.takeIf { state.pendingAvatar == null }
