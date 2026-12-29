import SwiftUI
import RedCodeNetworking
import RedCodeStorage

/// 聊天详情的语音 / 上传重试 / 附件草稿接线（批次 C 组件接入批次 B 聊天详情）。
extension ChatDetailView {
    /// 进入会话时挂接录音回调。
    func configureVoice() {
        voiceHold.canTranscribe = { [voiceTranscription] in voiceTranscription.availability.isUsable }
        voiceHold.onRecorded = { file in sendVoice(file) }
        voiceHold.onTranscribeRequested = { file in transcribeVoice(file) }
        voiceTranscription.refreshAvailability()
    }

    func toggleVoiceMode() {
        isVoiceMode.toggle()
        if isVoiceMode {
            showMorePanel = false
            showEmojiPalette = false
            voiceTranscription.refreshAvailability()
        }
    }

    /// 松手发送：录音文件直接作为语音消息发出（对照 Android，不经待发送列表）。
    func sendVoice(_ file: PreparedUploadFile) {
        guard let session = authController.session else { return }
        Task {
            do {
                _ = try await controller.sendPreparedMedia(
                    files: [file],
                    token: session.token,
                    currentUserID: session.user.id,
                    currentUserName: session.user.displayName
                )
            } catch {
                // 失败的消息保留为 failed，上传条上的“重试”可重发。
            }
        }
    }

    /// 上滑到“转文字”松手：离线识别，结果填入输入框供编辑，不自动发送；识别后删除临时录音。
    func transcribeVoice(_ file: PreparedUploadFile) {
        Task {
            let text = await voiceTranscription.transcribe(fileURL: file.localURL)
            try? FileManager.default.removeItem(at: file.localURL)
            if let text {
                applyTranscript(text)
            } else if case .failed(let message) = voiceTranscription.phase {
                toastMessage = message
                voiceTranscription.clearFailure()
            }
        }
    }

    private func applyTranscript(_ text: String) {
        if messageActions.editingMessage != nil {
            messageActions.editDraft = VoiceTranscriptMerger.merge(draft: messageActions.editDraft, transcript: text)
        } else {
            draftText = VoiceTranscriptMerger.merge(draft: draftText, transcript: text)
        }
        isVoiceMode = false
    }

    /// 转文字进行中的状态条：旋转指示 + 提示 + 取消。
    @ViewBuilder
    var transcriptionStatusRow: some View {
        if voiceTranscription.isTranscribing {
            HStack(spacing: 10) {
                ProgressView()
                Text(verbatim: RedCodeL10n.string("media_transcribing"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                V4LinkButton(title: RedCodeL10n.string("chat_cancel"), identifier: "voice-transcription-cancel") { voiceTranscription.cancel() }
                    .accessibilityIdentifier("voice-transcription-cancel")
            }
            .padding(.horizontal, 12)
            .frame(minHeight: 44)
            .background(theme.surfaces.field)
            .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
            .padding(.horizontal, 12)
            .padding(.top, 6)
            .accessibilityElement(children: .combine)
        }
    }

    /// 上传条的“重试”：重发最近一条本人发送失败的消息（附件意图由控制器保留）。
    func retryUpload() {
        guard let token = authController.session?.token,
              let failed = controller.messages.last(where: { $0.senderID == currentUserID && $0.status == .failed })
        else { return }
        Task {
            _ = try? await controller.resendMessage(messageID: failed.id, token: token)
        }
    }

    // MARK: 附件草稿

    func restoreAttachmentDraft() {
        guard pendingFiles.isEmpty else { return }
        let restored = attachmentDrafts.restore(roomID: chat.roomID)
        if !restored.isEmpty { pendingFiles = restored }
    }

    func persistAttachmentDraft() {
        try? attachmentDrafts.save(roomID: chat.roomID, files: pendingFiles)
    }

    // MARK: 文字草稿（011 T052）

    func restoreTextDraft() {
        guard draftText.isEmpty, let saved = draftStore?.draft(for: chat.roomID) else { return }
        typingSuppressedText = saved
        draftText = saved
    }

    /// 输入框文本变化 → “正在输入”上报（恢复草稿那一次跳过；隐私开关、节流由 `ChatTypingOutput` 负责）。
    func typingDraftChanged(_ text: String) {
        if let suppressed = typingSuppressedText {
            typingSuppressedText = nil
            if suppressed == text { return }
        }
        realtimeController.typingOutput.textChanged(roomID: chat.roomID, text: text)
    }

    func persistTextDraft(_ text: String) {
        draftStore?.setDraft(text, roomID: chat.roomID)
    }
}
