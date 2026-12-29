import SwiftUI
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#endif

/// 新建群组（011 T029 v4 重写视图层，原型 `groups.js` `viewNew`）：两步——
/// 1. 选人：已选成员条、搜索（备注 / 昵称 / 账号）、联系人多选，顶栏“下一步”；
/// 2. 群信息：群头像（可选照片，创建后上传）、群名称（必填，64 字）、群简介（可选，255 字）、成员列表，顶栏“创建”。
/// 创建沿用 `GroupManagementController.createGroup`（v3 接口不变）。
public struct CreateGroupView: View {
    @ObservedObject private var authController: AuthController
    @ObservedObject private var contactsController: ContactsController
    @ObservedObject private var groupController: GroupManagementController
    private let onCreated: (ChatSummary) async -> Void

    @State private var step = 1
    @State private var name = ""
    @State private var description = ""
    @State private var search = ""
    @State private var selectedIDs: Set<String> = []
    @State private var problem: V4CreateGroupRules.Problem?
    @State private var photoData: Data?
    @State private var showAvatarPicker = false
    @State private var inviteToast: String?
    @Environment(\.dismiss) private var dismiss

    public init(
        authController: AuthController,
        contactsController: ContactsController,
        groupController: GroupManagementController,
        onCreated: @escaping (ChatSummary) async -> Void
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        _groupController = ObservedObject(wrappedValue: groupController)
        self.onCreated = onCreated
    }

    private var people: [V4GroupPickPerson] {
        contactsController.contacts
            .map { V4GroupPickPerson(contact: $0) }
            .sorted { $0.title.localizedStandardCompare($1.title) == .orderedAscending }
    }

    private var avatars: V4GroupAvatars {
        V4GroupAvatars(
            context: ChatAvatarContext(token: authController.session?.token, mediaAPI: groupController.mediaAPI, avatarCache: groupController.avatarCache),
            contacts: contactsController.contacts
        )
    }

    public var body: some View {
        Group {
            if step == 1 {
                V4GroupPickContent(
                    title: RedCodeL10n.string("v4_groups_new_title"),
                    subtitle: RedCodeL10n.format("v4_groups_new_selected", selectedIDs.count, V4CreateGroupRules.memberLimit),
                    placeholder: RedCodeL10n.string("v4_groups_pick_new_placeholder"),
                    people: people,
                    selected: selectedIDs,
                    query: $search,
                    primaryTitle: RedCodeL10n.string("v4_groups_next"),
                    footerAction: nil,
                    nextAction: { step = 2 },
                    onBack: { dismiss() },
                    onToggle: toggle,
                    avatars: avatars
                )
            } else {
                V4GroupCreateInfoContent(
                    name: $name,
                    description: $description,
                    photo: photoImage,
                    members: people.filter { selectedIDs.contains($0.userID) },
                    selfName: authController.session?.user.displayName ?? "",
                    selfID: authController.groupUserID,
                    isSaving: groupController.isSaving,
                    errorMessage: problem.map { RedCodeL10n.string($0.messageKey) } ?? groupController.errorMessage,
                    onBack: { step = 1 },
                    onEditMembers: { step = 1 },
                    onPickPhoto: photoPicker,
                    onCreate: { Task { await create() } },
                    avatars: avatars
                )
            }
        }
        #if canImport(UIKit)
        .sheet(isPresented: $showAvatarPicker) {
            GroupAvatarPicker { data in
                showAvatarPicker = false
                if let data { photoData = data }
            }
        }
        #endif
        .onChange(of: name) { _ in problem = nil }
        .v4Toast($inviteToast)
        .task { await loadContacts() }
    }

    private var photoPicker: (() -> Void)? {
        #if canImport(UIKit)
        return { showAvatarPicker = true }
        #else
        return nil
        #endif
    }

    private var photoImage: Image? {
        #if canImport(UIKit)
        guard let photoData, let image = UIImage(data: photoData) else { return nil }
        return Image(uiImage: image)
        #else
        return nil
        #endif
    }

    private func toggle(_ id: String) {
        if selectedIDs.contains(id) {
            selectedIDs.remove(id)
        } else if selectedIDs.count < V4CreateGroupRules.memberLimit {
            selectedIDs.insert(id)
        }
    }

    private func loadContacts() async {
        guard let token = authController.groupToken else { return }
        do {
            try contactsController.loadCachedContacts()
        } catch {
            // 缓存失败不阻塞远端刷新。
        }
        try? await contactsController.refreshContacts(token: token)
    }

    private func create() async {
        if let problem = V4CreateGroupRules.validate(name: name, memberCount: selectedIDs.count) {
            self.problem = problem
            return
        }
        guard let token = authController.groupToken else { return }
        do {
            let chat = try await groupController.createGroup(
                name: name.trimmingCharacters(in: .whitespacesAndNewlines),
                description: description.trimmingCharacters(in: .whitespacesAndNewlines).groupTrimmedNonEmpty,
                memberIDs: Array(selectedIDs),
                token: token,
                inviteeName: { id in contactsController.contacts.first { $0.userID == id }?.displayName ?? id }
            )
            if let photoData {
                // 头像上传失败不影响群已创建；之后可在群管理里重新设置。
                try? await groupController.uploadAvatar(
                    roomID: chat.roomID, data: photoData, fileName: "group-avatar.jpg", contentType: "image/jpeg", token: token
                )
            }
            if let outcome = groupController.infoMessage {
                // 019：有人改为收到群邀请或被拒绝时先提示，再进入新群。
                inviteToast = outcome
                groupController.clearInfoMessage()
                try? await Task.sleep(nanoseconds: 1_600_000_000)
            }
            await onCreated(chat)
            dismiss()
        } catch {
            // 控制器已记录错误。
        }
    }
}
