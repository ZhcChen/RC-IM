package com.redcode.im.androidapp.ui.i18n

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

/** 单元测试里 AppText 按简体中文资源解析，因此映射结果与服务端原文一致，用于验证命中与参数代入。 */
class ServerMessageTextTest {
    @Test
    fun exactMessages_mapToResources() {
        listOf(
            "群成员已达到上限",
            "只有群主和管理员可以发起投票",
            "只有群主和管理员可以审核入群邀请",
            "管理员不能撤回群主的消息",
            "只有群主和管理员可以置顶/取消置顶消息",
            "拒绝原因不能超过 200 字",
            "当前不允许撤回好友申请",
        ).forEach { message ->
            assertNotNull("未映射: $message", serverMessageRes(message))
            assertEquals(message, localizeServerMessage(message))
        }
    }

    @Test
    fun friendRequestWithdrawDisabled_mapsToDedicatedResource() {
        assertEquals(
            com.redcode.im.androidapp.R.string.server_msg_friend_request_withdraw_disabled,
            serverMessageRes("当前不允许撤回好友申请"),
        )
    }

    @Test
    fun exactMessage_toleratesSurroundingWhitespace() {
        assertNotNull(serverMessageRes("  群成员已达到上限\n"))
    }

    @Test
    fun templateMessage_substitutesNumber() {
        assertEquals("可添加成员数量超出上限，仅剩 3 个名额", localizeServerMessage("可添加成员数量超出上限，仅剩 3 个名额"))
        assertEquals("可添加成员数量超出上限，仅剩 12 个名额", localizeServerMessage(" 可添加成员数量超出上限，仅剩 12 个名额 "))
        assertEquals("可添加成员数量超出上限，仅剩 0 个名额", localizeServerMessage("可添加成员数量超出上限，仅剩 0 个名额"))
    }

    @Test
    fun templateMessage_rejectsNonNumericOrExtraText() {
        val bad = "可添加成员数量超出上限，仅剩 abc 个名额"
        assertEquals(bad, localizeServerMessage(bad))
        val extra = "可添加成员数量超出上限，仅剩 3 个名额，请重试"
        assertEquals(extra, localizeServerMessage(extra))
    }

    @Test
    fun uploadSizeTemplate_substitutesNumber() {
        assertEquals("文件大小超出限制，最大允许30MB", localizeServerMessage("文件大小超出限制，最大允许30MB"))
        assertEquals("文件大小超出限制，最大允许2048MB", localizeServerMessage(" 文件大小超出限制，最大允许2048MB "))
        assertEquals("附件总大小超出限制，最大允许2048MB", localizeServerMessage("附件总大小超出限制，最大允许2048MB"))
        // 非数字参数不命中，保持原文
        assertEquals("文件大小超出限制，最大允许abcMB", localizeServerMessage("文件大小超出限制，最大允许abcMB"))
    }

    @Test
    fun unsupportedMimeTemplate_substitutesStringArgument() {
        assertEquals("不支持的文件类型: application/octet-stream", localizeServerMessage("不支持的文件类型: application/octet-stream"))
        assertEquals("不支持的文件类型: video/x-matroska", localizeServerMessage("不支持的文件类型: video/x-matroska"))
    }

    @Test
    fun unknownAndNull_passThrough() {
        assertEquals("some english error", localizeServerMessage("some english error"))
        assertNull(localizeServerMessage(null))
        assertNull(serverMessageRes("未知的中文错误"))
    }

    @Test
    fun groupContactAdminsDisabled_mapsChineseAndSpanishRaw() {
        val res = com.redcode.im.androidapp.R.string.server_msg_group_contact_admins_disabled
        assertEquals(res, serverMessageRes("该群不允许成员私聊群主或管理员"))
        assertEquals(
            res,
            serverMessageRes("Este grupo no permite que los miembros escriban en privado al propietario o a los administradores"),
        )
        val resolved = ServerErrorText.resolve(403, 40301, "该群不允许成员私聊群主或管理员", com.redcode.im.androidapp.core.model.AppLanguage.English)
        assertEquals(ServerErrorText.Resolution.Localized(res), resolved)
        assertEquals("该群不允许成员私聊群主或管理员", localizeServerFailure(403, 40301, "该群不允许成员私聊群主或管理员"))
    }
}
