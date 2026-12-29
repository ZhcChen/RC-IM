package com.redcode.im.androidapp.feature.contacts

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.selection.selectable
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.feature.settings.v4.V4AcctField
import com.redcode.im.androidapp.feature.settings.v4.V4AcctFootButton
import com.redcode.im.androidapp.feature.settings.v4.V4AcctNote
import com.redcode.im.androidapp.feature.settings.v4.V4AcctResult
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.feature.settings.v4.v4AcctDivider
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * 举报用户（v4 外观，版式参照原型 `group/<id>/report` 与 `report/done`，011 T031）：举报对象、原因单选、
 * 情况说明（计数 n/500）、1～4 张截图、底部红色“提交举报”；提交成功后显示结果页。
 * 原因、校验、上传与提交沿用 [ReportViewModel]。019 FR-033：“附带最近 20 条聊天记录”默认勾选，勾选时截图可选。
 */
@Composable
fun ContactReportScreen(
    contact: Contact,
    viewModel: ReportViewModel,
    accessToken: String,
    avatarCacheRepository: com.redcode.im.androidapp.data.media.AvatarCacheRepository?,
    onBack: () -> Unit,
) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val colors = V4Theme.colors
    val screenshotReadError = appString(R.string.report_screenshot_read_failed)
    val screenshotLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
            if (uris.isEmpty()) return@rememberLauncherForActivityResult
            scope.launch {
                runCatchingCancellable {
                    uris.map { uri -> readReportScreenshot(context, uri) }
                }.onSuccess { files ->
                    viewModel.uploadScreenshots(files)
                }.onFailure {
                    if (it is kotlinx.coroutines.CancellationException) throw it
                    viewModel.showScreenshotReadError(screenshotReadError)
                }
            }
        }

    V4AcctScaffold(
        title = appString(R.string.report_user),
        onBack = onBack,
        modifier = Modifier.testTag("contact-report-screen"),
        backTag = "contact-report-back",
    ) {
        if (v4ReportPhase(uiState) == V4ReportPhase.Success) {
            V4AcctResult(
                title = appString(R.string.report_submitted),
                text = appString(R.string.report_success_description),
                actionLabel = appString(R.string.back_to_contacts),
                onAction = onBack,
                modifier = Modifier.testTag("report-success"),
                actionTag = "report-finish",
            )
            return@V4AcctScaffold
        }
        Column(Modifier.fillMaxWidth().testTag("report-form")) {
            // 举报对象（原型 `.gx-mhead`）
            Row(
                Modifier
                    .padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 2.dp)
                    .fillMaxWidth()
                    .background(colors.sectionBackground, V4Theme.shapes.md)
                    .padding(14.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                V4CachedAvatar(
                    kind = CachedAvatarKind.User,
                    entityId = contact.userId,
                    objectKey = contact.avatarObjectKey,
                    avatarUrl = contact.avatarUrl,
                    name = contact.displayName,
                    token = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    size = 48.dp,
                )
                Column(Modifier.weight(1f)) {
                    Text(appString(R.string.report_target), style = V4Theme.typography.xs, color = colors.textSecondary)
                    Text(
                        contact.displayName,
                        style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                        color = colors.text,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            V4Section(title = appString(R.string.report_reason)) {
                V4ReportReasons.forEachIndexed { index, reason ->
                    V4ReportReasonRow(
                        label = appString(v4ReportReasonLabel(reason)),
                        selected = uiState.reason == reason,
                        divider = index > 0,
                        tag = "report-reason-$reason",
                        onSelect = { viewModel.onReasonChange(reason) },
                    )
                }
            }
            V4AcctField(
                value = uiState.detail,
                onValueChange = viewModel::onDetailChange,
                tag = "report-detail",
                label = appString(R.string.report_detail),
                placeholder = appString(R.string.report_detail_hint),
                minLines = 5,
            )
            Text(
                v4ReportDetailCounter(uiState.detail),
                style = V4Theme.typography.xs,
                color = colors.textSecondary,
                textAlign = TextAlign.End,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 32.dp).testTag("report-detail-count"),
            )
            V4ReportIncludeRecentSection(uiState.includeRecentMessages, viewModel::onIncludeRecentMessagesChange)
            V4Section(
                title = appString(R.string.report_screenshots),
                footer = appString(if (uiState.screenshotRequired) R.string.report_screenshot_limit else R.string.v4_019p_report_screenshots_optional),
            ) {
                uiState.screenshots.forEachIndexed { index, screenshot ->
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .heightIn(min = 46.dp)
                            .v4AcctDivider(index > 0, colors.separator, 56.dp)
                            .padding(horizontal = 14.dp)
                            .testTag("report-file-$index"),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        V4IconBlock(R.drawable.v4_ic_image, V4IconTint.Blue)
                        Text(
                            screenshot.name,
                            style = V4Theme.typography.md,
                            color = colors.text,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f),
                        )
                        Box(
                            Modifier
                                .size(32.dp)
                                .clickable(remember { MutableInteractionSource() }, indication = null, enabled = !uiState.isUploading, role = Role.Button) {
                                    viewModel.removeScreenshot(index)
                                }
                                .testTag("report-remove-file-$index"),
                            contentAlignment = Alignment.Center,
                        ) {
                            V4Icon(R.drawable.v4_ic_close, contentDescription = appString(R.string.remove), size = 16.dp, tint = colors.textSecondary)
                        }
                    }
                }
                val canAdd = v4ReportCanAddScreenshot(uiState)
                Row(
                    Modifier
                        .fillMaxWidth()
                        .heightIn(min = 46.dp)
                        .v4AcctDivider(uiState.screenshots.isNotEmpty(), colors.separator, 14.dp)
                        .alpha(if (canAdd || uiState.isUploading) 1f else 0.4f)
                        .clickable(remember { MutableInteractionSource() }, indication = null, enabled = canAdd, role = Role.Button) {
                            screenshotLauncher.launch(arrayOf("image/*"))
                        }
                        .padding(horizontal = 14.dp)
                        .testTag("report-add-screenshots"),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    Box(Modifier.size(30.dp), contentAlignment = Alignment.Center) {
                        if (uiState.isUploading) {
                            V4Spinner(size = 18.dp)
                        } else {
                            V4Icon(R.drawable.v4_ic_plus, contentDescription = null, size = 22.dp, tint = colors.accent)
                        }
                    }
                    Text(appString(v4ReportAddLabel(uiState.isUploading)), style = V4Theme.typography.md, color = colors.accent, modifier = Modifier.weight(1f))
                }
            }
            uiState.errorMessage?.let { V4AcctNote(it, warn = true, textTag = "report-error") }
            V4AcctFootButton(
                text = appString(v4ReportSubmitLabel(uiState.isSubmitting)),
                onClick = { viewModel.submit(ReportTargetType.User, contact.userId) },
                tag = "report-submit",
                enabled = uiState.canSubmit,
                kind = V4ButtonKind.Danger,
            )
        }
    }
}

/** 原因单选行（原型 `.cell` + 勾选）：选中态写入无障碍语义，便于插桩断言。 */
@Composable
private fun V4ReportReasonRow(label: String, selected: Boolean, divider: Boolean, tag: String, onSelect: () -> Unit) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 46.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .v4AcctDivider(divider, colors.separator, 14.dp)
            .selectable(selected = selected, interactionSource = interaction, indication = null, role = Role.RadioButton, onClick = onSelect)
            .padding(horizontal = 14.dp, vertical = 10.dp)
            .testTag(tag),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Text(label, style = V4Theme.typography.md, color = colors.text, modifier = Modifier.weight(1f))
        V4Check(selected)
    }
}

private suspend fun readReportScreenshot(context: Context, uri: Uri): AttachmentUploadPayload =
    withContext(Dispatchers.IO) {
        val resolver = context.contentResolver
        val mime = resolver.getType(uri)
        val name =
            resolver.query(uri, null, null, null, null)?.use { cursor ->
                val nameIndex = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (cursor.moveToFirst() && nameIndex >= 0) cursor.getString(nameIndex) else null
            } ?: uri.lastPathSegment?.substringAfterLast('/') ?: "screenshot.png"
        val bytes = resolver.openInputStream(uri)?.use { readBoundedScreenshotBytes(it, MAX_REPORT_SCREENSHOT_BYTES) }
            ?: error(AppText.string(R.string.g2_screenshot_read_failed))
        AttachmentUploadPayload(
            bytes = bytes,
            fileName = name,
            mime = mime ?: "image/png",
            size = bytes.size.toLong(),
        )
    }

private const val MAX_REPORT_SCREENSHOT_BYTES = 16 * 1024 * 1024

private fun readBoundedScreenshotBytes(input: java.io.InputStream, maxBytes: Int): ByteArray {
    val out = java.io.ByteArrayOutputStream()
    val buffer = ByteArray(16 * 1024)
    var total = 0
    while (true) {
        val read = input.read(buffer)
        if (read < 0) break
        total += read
        check(total <= maxBytes) { AppText.string(R.string.g2_screenshot_read_failed) }
        out.write(buffer, 0, read)
    }
    return out.toByteArray()
}

/** 019 FR-033：“附带最近 20 条聊天记录”勾选（默认勾选），说明勾选后截图可选。用户举报与群举报共用。 */
@Composable
internal fun V4ReportIncludeRecentSection(checked: Boolean, onChange: (Boolean) -> Unit) {
    V4Section {
        com.redcode.im.androidapp.ui.v4.V4ListRow(
            appString(R.string.v4_019p_report_include_recent),
            subtitle = appString(R.string.v4_019p_report_include_recent_note),
            leading = { V4IconBlock(R.drawable.v4_ic_chats, V4IconTint.Blue) },
            trailing = com.redcode.im.androidapp.ui.v4.V4RowTrailing.Switch(checked, onChange),
            modifier = Modifier.testTag("report-include-recent"),
        )
    }
}
