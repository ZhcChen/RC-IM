package com.redcode.im.androidapp.feature.contacts

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ContactRelation

// v4 扫码名片与举报页（011 T031）的纯显示逻辑：关系判定、校验与提交仍由 ContactsViewModel / ReportViewModel 负责。

// region 扫码名片

/** 名片主操作（原型 `scan/user/<id>`）：与 v3 名片按钮一致，按关系与“已发送”状态决定。 */
enum class V4ScanCardAction { Message, AddFriend, RequestSent, Respond, None }

fun v4ScanCardAction(relation: ContactRelation, requestSent: Boolean): V4ScanCardAction =
    when (relation) {
        ContactRelation.Friend -> V4ScanCardAction.Message
        ContactRelation.None -> if (requestSent) V4ScanCardAction.RequestSent else V4ScanCardAction.AddFriend
        ContactRelation.OutgoingPending -> V4ScanCardAction.RequestSent
        ContactRelation.IncomingPending -> V4ScanCardAction.Respond
        ContactRelation.Self -> V4ScanCardAction.None
    }

/** v3 的关系推断：本地没有关系但扫码结果标记为好友时按好友处理。 */
fun v4ScanCardRelation(resolved: ContactRelation, isFriend: Boolean?, override: ContactRelation? = null): ContactRelation =
    override ?: if (resolved == ContactRelation.None && isFriend == true) ContactRelation.Friend else resolved

/** 账号行（原型 `@username`）：账号为空（群资料仅管理员可见等）时不显示。 */
fun v4ScanCardHandle(accountName: String): String? = accountName.takeIf { it.isNotBlank() }?.let { "@$it" }

/** 备注显示：未设置时返回 null（界面显示“未设置”）。 */
fun v4ScanCardRemark(remark: String?): String? = remark?.takeIf { it.isNotBlank() }

/** 备注输入上限沿用 v3（24 字）。 */
const val V4_SCAN_CARD_REMARK_MAX = 24

fun v4ScanCardRemarkDraft(value: String): String = value.take(V4_SCAN_CARD_REMARK_MAX)

// endregion

// region 举报

/** 举报原因（v3 四项，提交值为中文原文，界面按资源翻译）。 */
val V4ReportReasons: List<String> = listOf("骚扰信息", "欺诈风险", "不当内容", "其他")

@StringRes
fun v4ReportReasonLabel(reason: String): Int =
    when (reason) {
        "骚扰信息" -> R.string.report_reason_harassment
        "欺诈风险" -> R.string.report_reason_fraud
        "不当内容" -> R.string.report_reason_inappropriate_content
        else -> R.string.report_reason_other
    }

/** 截图上限与说明上限沿用 ReportViewModel（4 张 / 500 字）。 */
const val V4_REPORT_MAX_SCREENSHOTS = 4
const val V4_REPORT_DETAIL_MAX = 500

/** 还能否添加截图：上传中或已满 4 张时不可添加。 */
fun v4ReportCanAddScreenshot(state: ReportUiState): Boolean =
    !state.isUploading && state.screenshots.size < V4_REPORT_MAX_SCREENSHOTS

@StringRes
fun v4ReportAddLabel(isUploading: Boolean): Int = if (isUploading) R.string.uploading else R.string.add_screenshots

@StringRes
fun v4ReportSubmitLabel(isSubmitting: Boolean): Int = if (isSubmitting) R.string.submitting else R.string.submit_report

/** 说明计数（原型 `n/500`）。 */
fun v4ReportDetailCounter(detail: String): String = "${detail.length}/$V4_REPORT_DETAIL_MAX"

/** 页面阶段：提交成功显示结果页，否则显示表单。 */
enum class V4ReportPhase { Form, Success }

fun v4ReportPhase(state: ReportUiState): V4ReportPhase = if (state.success) V4ReportPhase.Success else V4ReportPhase.Form

// endregion
