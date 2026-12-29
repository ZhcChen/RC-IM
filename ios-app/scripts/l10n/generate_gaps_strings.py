#!/usr/bin/env python3
"""生成 019 消息与隐私补齐的本地化表 `L10nGaps.strings`（9 种语言）。

源数据在本文件 `STRINGS`：每个 key 给出 zh（简体）、en、es，可选 zht（繁体）。
ja / de / fr / ru / hi 暂用英文（键齐全，翻译后续补）；zht 缺省时用简体。
用法：python3 ios-app/scripts/l10n/generate_gaps_strings.py
"""
import os

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "Sources", "RedCodeFeatures", "Resources")

# key: (zh, en, es[, zht])
STRINGS = {
    # 保留原文标签（014 / 019 FR-011）
    "v4_retained_recalled": ("已撤回", "Recalled", "Eliminado", "已收回"),
    "v4_retained_peer_deleted_chat": ("对方已删除聊天记录", "Contact deleted the chat", "El contacto eliminó el chat", "對方已刪除聊天記錄"),
    "v4_retained_peer_cleared_history": ("对方已清空聊天记录", "Contact cleared the chat history", "El contacto vació el historial", "對方已清空聊天記錄"),
    "v4_retained_peer_removed_you": ("对方已删除你", "This contact removed you", "Este contacto te eliminó", "對方已刪除你"),
    "v4_retained_notice_cleared": ("对方已清空聊天记录 · 历史消息仍保留", "Contact cleared the chat history · messages are kept here", "El contacto vació el historial · los mensajes se conservan aquí", "對方已清空聊天記錄 · 歷史訊息仍保留"),
    "v4_retained_notice_deleted": ("对方已删除聊天记录 · 历史消息仍保留", "Contact deleted the chat · messages are kept here", "El contacto eliminó el chat · los mensajes se conservan aquí", "對方已刪除聊天記錄 · 歷史訊息仍保留"),
    "v4_retained_notice_removed": ("对方已删除你 · 历史消息仍保留", "This contact removed you · messages are kept here", "Este contacto te eliminó · los mensajes se conservan aquí", "對方已刪除你 · 歷史訊息仍保留"),
    # 存储分类（FR-031）
    "v4_storage_category_image": ("图片", "Photos", "Fotos", "圖片"),
    "v4_storage_category_video": ("视频", "Videos", "Videos", "影片"),
    "v4_storage_category_file": ("文件", "Files", "Archivos", "檔案"),
    "v4_storage_category_voice": ("语音", "Voice messages", "Mensajes de voz", "語音"),
    "v4_storage_category_other": ("其他", "Other", "Otros", "其他"),
    "v4_storage_total": ("本机缓存", "Cached on this device", "En caché en este dispositivo", "本機快取"),
    "v4_storage_clear_category": ("清除%@", "Clear %@", "Borrar %@", "清除%@"),
    "v4_storage_clear_confirm_title": ("清除%@缓存？", "Clear cached %@?", "¿Borrar %@ en caché?", "清除%@快取？"),
    "v4_storage_clear_confirm_message": ("只删除本机缓存，需要时可重新下载。", "Only the copy on this device is removed. You can download it again later.", "Solo se elimina la copia de este dispositivo. Podrás descargarla de nuevo.", "只刪除本機快取，需要時可重新下載。"),
    "v4_storage_breakdown": ("按类型", "By type", "Por tipo", "依類型"),
    "v4_storage_files_count": ("%d 个", "%d items", "%d elementos", "%d 個"),
    "v4_auto_download_wifi": ("使用 Wi‑Fi 时", "On Wi‑Fi", "Con Wi‑Fi", "使用 Wi‑Fi 時"),
    "v4_auto_download_cellular": ("使用移动网络时", "On mobile data", "Con datos móviles", "使用行動網路時"),
    "v4_auto_download_private": ("私聊", "Private chats", "Chats privados", "私聊"),
    "v4_auto_download_group": ("群组", "Groups", "Grupos", "群組"),
    "v4_auto_download_media_image": ("图片", "Photos", "Fotos", "圖片"),
    "v4_auto_download_media_video": ("视频", "Videos", "Videos", "影片"),
    "v4_auto_download_media_file": ("文件", "Files", "Archivos", "檔案"),
    "v4_auto_download_media_voice": ("语音", "Voice messages", "Mensajes de voz", "語音"),
    "v4_auto_download_none": ("不自动下载", "Off", "Desactivado", "不自動下載"),
    "v4_auto_download_size_limit": ("文件大小上限", "File size limit", "Límite de tamaño", "檔案大小上限"),
    "v4_auto_download_size_unlimited": ("不限", "No limit", "Sin límite", "不限"),
    "v4_auto_download_footer": ("超过上限的文件和视频需要手动下载；只在本设备生效。", "Files and videos above the limit are downloaded manually. Applies to this device only.", "Los archivos y videos que superen el límite se descargan manualmente. Solo en este dispositivo.", "超過上限的檔案與影片需手動下載；只在本裝置生效。"),
    "v4_auto_download_reset": ("恢复默认设置", "Reset to defaults", "Restablecer valores", "恢復預設設定"),
    # 拉群隐私（FR-034）
    "v4_privacy_exception_limit": ("每个名单最多 %d 人", "Up to %d people per list", "Hasta %d personas por lista", "每個名單最多 %d 人"),
    "v4_group_invite_sent": ("已向 %@ 发送群邀请", "Group invitation sent to %@", "Invitación al grupo enviada a %@", "已向 %@ 發送群邀請"),
    "v4_group_invite_rejected": ("%@ 拒绝被拉入群聊", "%@ can't be added to groups", "%@ no permite que lo agreguen a grupos", "%@ 拒絕被拉入群聊"),
    "v4_list_separator": ("、", ", ", ", ", "、"),
    "v4_names_and_more": ("%@ 等 %d 人", "%@ and %d in total", "%@ y otros (%d en total)", "%@ 等 %d 人"),
    "v4_privacy_group_invite": ("谁可以拉我进群", "Who can add me to groups", "Quién puede agregarme a grupos", "誰可以拉我進群"),
    "v4_privacy_group_invite_everyone": ("所有人", "Everybody", "Todos", "所有人"),
    "v4_privacy_group_invite_contacts": ("我的联系人", "My contacts", "Mis contactos", "我的聯絡人"),
    "v4_privacy_group_invite_nobody": ("没有人", "Nobody", "Nadie", "沒有人"),
    "v4_privacy_group_invite_footer": ("不允许直接拉你进群的人会改为向你发送群邀请；拉黑的人无法邀请你。", "People who can't add you directly will send you a group invitation instead. Blocked users can't invite you.", "Quien no pueda agregarte directamente te enviará una invitación. Los usuarios bloqueados no pueden invitarte.", "不允許直接拉你進群的人會改為向你發送群邀請；封鎖的人無法邀請你。"),
    "v4_privacy_exceptions": ("例外", "Exceptions", "Excepciones", "例外"),
    "v4_privacy_always_allow": ("总是允许", "Always allow", "Permitir siempre", "總是允許"),
    "v4_privacy_never_allow": ("从不允许", "Never allow", "No permitir nunca", "從不允許"),
    "v4_privacy_exceptions_count": ("%d 人", "%d people", "%d personas", "%d 人"),
    "v4_privacy_exceptions_add": ("添加联系人", "Add contacts", "Agregar contactos", "新增聯絡人"),
    "v4_privacy_exceptions_empty": ("还没有添加任何人", "No one added yet", "Aún no hay nadie", "還沒有新增任何人"),
    "v4_privacy_exceptions_footer": ("例外名单优先于上方设置；同一个人只能在一个名单里。", "Exceptions override the setting above. Each person can only be in one list.", "Las excepciones tienen prioridad sobre el ajuste. Cada persona solo puede estar en una lista.", "例外名單優先於上方設定；同一個人只能在一個名單裡。"),
    "v4_privacy_exceptions_phone_title": ("手机号 · 例外", "Phone number · Exceptions", "Número de teléfono · Excepciones", "手機號碼 · 例外"),
    "v4_privacy_exceptions_discovery_title": ("通过手机号找到我 · 例外", "Find me by phone · Exceptions", "Encontrarme por teléfono · Excepciones", "透過手機號碼找到我 · 例外"),
    "v4_privacy_exceptions_group_title": ("拉我进群 · 例外", "Add me to groups · Exceptions", "Agregarme a grupos · Excepciones", "拉我進群 · 例外"),
    "v4_privacy_exceptions_remove": ("移除", "Remove", "Quitar", "移除"),
    # 自动翻译（FR-030）
    "v4_translate_lang_zh": ("中文", "Chinese", "Chino", "中文"),
    "v4_translate_lang_en": ("英语", "English", "Inglés", "英語"),
    "v4_translate_lang_es": ("西班牙语", "Spanish", "Español", "西班牙語"),
    "v4_auto_translate_title": ("自动翻译", "Auto-translate", "Traducción automática", "自動翻譯"),
    "v4_auto_translate_receive": ("接收消息自动翻译", "Translate incoming messages", "Traducir mensajes recibidos", "接收訊息自動翻譯"),
    "v4_auto_translate_keep_original": ("发出翻译时保留原文", "Keep original when sending translations", "Conservar el original al enviar traducciones", "發出翻譯時保留原文"),
    "v4_auto_translate_target": ("翻译为", "Translate to", "Traducir a", "翻譯為"),
    "v4_auto_translate_follow_ui": ("跟随界面语言", "Same as app language", "Igual que el idioma de la app", "跟隨介面語言"),
    "v4_auto_translate_skip": ("不翻译的语言", "Don't translate", "No traducir", "不翻譯的語言"),
    "v4_auto_translate_skip_none": ("无", "None", "Ninguno", "無"),
    "v4_auto_translate_footer": ("设置跟随账号，在你的所有设备上生效；可在聊天里单独调整。", "Synced to your account on all devices. You can also adjust it per chat.", "Se sincroniza con tu cuenta en todos tus dispositivos. También puedes ajustarlo por chat.", "設定跟隨帳號，在你的所有裝置上生效；可在聊天中單獨調整。"),
    "v4_auto_translate_room": ("本聊天自动翻译", "Auto-translate in this chat", "Traducción automática en este chat", "本聊天自動翻譯"),
    "v4_auto_translate_room_follow": ("跟随账号设置", "Use account setting", "Usar ajuste de la cuenta", "跟隨帳號設定"),
    "v4_auto_translate_room_on": ("开启", "On", "Activada", "開啟"),
    "v4_auto_translate_room_off": ("关闭", "Off", "Desactivada", "關閉"),
    "v4_auto_translate_peer_lang": ("对方语言", "Their language", "Idioma del contacto", "對方語言"),
    "v4_auto_translate_detect": ("自动识别", "Detect automatically", "Detectar automáticamente", "自動識別"),
    # 已注销（FR-015）
    "v4_account_deleted_name": ("%@（已注销）", "%@ (deleted)", "%@ (eliminada)", "%@（已註銷）"),
    "v4_account_deleted_tag": ("已注销", "Deleted account", "Cuenta eliminada", "已註銷"),
    "v4_peer_account_deleted_banner": ("对方已注销账号", "This account has been deleted", "Esta cuenta fue eliminada", "對方已註銷帳號"),
    "v4_peer_account_deleted_composer": ("对方已注销账号，无法发送消息", "This account was deleted. You can't send messages.", "Esta cuenta fue eliminada. No puedes enviar mensajes.", "對方已註銷帳號，無法傳送訊息"),
    "v4_error_peer_account_deleted": ("对方已注销账号，无法发送消息", "This account was deleted. You can't send messages.", "Esta cuenta fue eliminada. No puedes enviar mensajes.", "對方已註銷帳號，無法傳送訊息"),
    # 删除确认（FR-005）
    "v4_delete_messages_title": ("删除 %d 条消息？", "Delete %d messages?", "¿Eliminar %d mensajes?", "刪除 %d 則訊息？"),
    "v4_delete_message_title": ("删除消息？", "Delete message?", "¿Eliminar mensaje?", "刪除訊息？"),
    "v4_delete_message_text": ("只从你的设备上删除，对方仍能看到。", "It will be removed only for you. Others can still see it.", "Solo se eliminará para ti. Los demás aún podrán verlo.", "只從你的裝置上刪除，對方仍能看到。"),
    "v4_delete_also_for_peer": ("同时为 %@ 删除", "Also delete for %@", "Eliminar también para %@", "同時為 %@ 刪除"),
    "v4_peer_generic": ("对方", "the other person", "la otra persona", "對方"),
    "v4_chat_leave_and_delete_title": ("退出并删除群组？", "Leave and delete group?", "¿Salir y eliminar el grupo?", "退出並刪除群組？"),
    "v4_chat_delete_title": ("删除聊天？", "Delete chat?", "¿Eliminar chat?", "刪除聊天？"),
    "v4_chat_leave_and_delete_message": ("你将退出“%@”，聊天记录会从你的设备中删除。", "You'll leave \"%@\" and its history will be removed for you.", "Saldrás de «%@» y su historial se eliminará para ti.", "你將退出「%@」，聊天記錄會從你的裝置中刪除。"),
    "v4_chat_delete_message": ("与“%@”的聊天将从列表中移除，你这边的聊天记录会被删除。", "The chat with \"%@\" will be removed and its history deleted for you.", "El chat con «%@» se quitará y su historial se eliminará para ti.", "與「%@」的聊天將從列表中移除，你這邊的聊天記錄會被刪除。"),
    "v4_chat_leave_and_delete_action": ("退出并删除", "Leave and delete", "Salir y eliminar", "退出並刪除"),
    "v4_chat_deleted_toast": ("已删除聊天", "Chat deleted", "Chat eliminado", "已刪除聊天"),
    "v4_chat_left_deleted_toast": ("已退出并删除", "Left and deleted", "Saliste y se eliminó", "已退出並刪除"),
    "v4_messages_deleted_toast": ("已删除 %d 条消息", "%d messages deleted", "%d mensajes eliminados", "已刪除 %d 則訊息"),
    "v4_messages_recalled_toast": ("已撤回 %d 条消息", "%d messages recalled", "%d mensajes eliminados para todos", "已收回 %d 則訊息"),
    "v4_messages_recall_skipped": ("%d 条消息无法撤回", "%d messages couldn't be recalled", "No se pudieron eliminar %d mensajes para todos", "%d 則訊息無法收回"),
    "v4_recall_confirm_title": ("撤回消息？", "Recall message?", "¿Eliminar para todos?", "收回訊息？"),
    "v4_recall_confirm_title_count": ("撤回 %d 条消息？", "Recall %d messages?", "¿Eliminar %d mensajes para todos?", "收回 %d 則訊息？"),
    "v4_recall_confirm_text": ("撤回后双方都将看不到这些消息。", "They will be removed for everyone in this chat.", "Se eliminarán para todos en este chat.", "收回後雙方都將看不到這些訊息。"),
    "v4_chat_menu_recall": ("撤回", "Recall", "Eliminar para todos", "收回"),
    "v4_chat_menu_delete_for_me": ("删除", "Delete", "Eliminar", "刪除"),
    "v4_relay_only_local_delete": ("当前模式下服务器不保存消息，已从本设备删除。", "Messages aren't stored on the server in this mode. Removed from this device.", "En este modo el servidor no guarda mensajes. Se eliminó de este dispositivo.", "目前模式下伺服器不保存訊息，已從本裝置刪除。"),
    # 已归档（FR-003）
    "v4_archived_title": ("已归档", "Archived", "Archivados", "已封存"),
    "v4_archived_entry": ("已归档聊天", "Archived chats", "Chats archivados", "已封存聊天"),
    "v4_archived_empty": ("没有已归档的聊天", "No archived chats", "No hay chats archivados", "沒有已封存的聊天"),
    "v4_archived_unarchive": ("取消归档", "Unarchive", "Desarchivar", "取消封存"),
    "v4_archived_footer": ("有新消息时，归档的聊天会自动回到聊天列表。", "Archived chats return to the list when a new message arrives.", "Los chats archivados vuelven a la lista cuando llega un mensaje nuevo.", "有新訊息時，封存的聊天會自動回到聊天列表。"),
    # 资料页（FR-020～FR-022）
    "v4_mute_for": ("静音时长", "Mute for", "Silenciar durante", "靜音時長"),
    "v4_mute_1h": ("1 小时", "1 hour", "1 hora", "1 小時"),
    "v4_mute_8h": ("8 小时", "8 hours", "8 horas", "8 小時"),
    "v4_mute_1d": ("1 天", "1 day", "1 día", "1 天"),
    "v4_mute_7d": ("7 天", "7 days", "7 días", "7 天"),
    "v4_mute_forever": ("永久", "Forever", "Siempre", "永久"),
    "v4_muted_until": ("静音至 %@", "Muted until %@", "Silenciado hasta %@", "靜音至 %@"),
    "v4_unmute": ("取消静音", "Unmute", "Activar sonido", "取消靜音"),
    "v4_media_tab_media": ("媒体", "Media", "Multimedia", "媒體"),
    "v4_media_tab_file": ("文件", "Files", "Archivos", "檔案"),
    "v4_media_tab_link": ("链接", "Links", "Enlaces", "連結"),
    "v4_media_tab_voice": ("语音", "Voice", "Voz", "語音"),
    "v4_media_empty_media": ("还没有图片或视频", "No photos or videos yet", "Aún no hay fotos ni videos", "還沒有圖片或影片"),
    "v4_media_empty_file": ("还没有文件", "No files yet", "Aún no hay archivos", "還沒有檔案"),
    "v4_media_empty_link": ("还没有链接", "No links yet", "Aún no hay enlaces", "還沒有連結"),
    "v4_media_empty_voice": ("还没有语音", "No voice messages yet", "Aún no hay mensajes de voz", "還沒有語音"),
    "v4_media_local_only": ("仅显示本设备已下载的内容", "Showing only content downloaded on this device", "Solo se muestra el contenido descargado en este dispositivo", "僅顯示本裝置已下載的內容"),
    "v4_media_load_more": ("加载更多", "Load more", "Cargar más", "載入更多"),
    "v4_bio": ("个人简介", "Bio", "Biografía", "個人簡介"),
    "v4_bio_placeholder": ("介绍一下自己", "A few words about you", "Unas palabras sobre ti", "介紹一下自己"),
    "v4_bio_footer": ("最多 %d 个字，好友可见。", "Up to %d characters, visible to your contacts.", "Hasta %d caracteres, visible para tus contactos.", "最多 %d 個字，好友可見。"),
    "v4_bio_too_long": ("个人简介最多 %d 个字", "Bio can be up to %d characters", "La biografía admite hasta %d caracteres", "個人簡介最多 %d 個字"),
    "v4_bio_saved": ("已保存", "Saved", "Guardado", "已儲存"),
    "v4_bio_empty": ("未设置", "Not set", "Sin definir", "未設定"),
    # 二维码（FR-023）
    "scan_error_qr_expired": ("二维码已失效", "This QR code is no longer valid", "Este código QR ya no es válido", "QR 碼已失效"),
    "v4_qr_reset": ("重置二维码", "Reset QR code", "Restablecer código QR", "重設 QR 碼"),
    "v4_qr_reset_confirm_title": ("重置二维码？", "Reset QR code?", "¿Restablecer código QR?", "重設 QR 碼？"),
    "v4_qr_reset_confirm_message": ("重置后，旧的二维码和链接将立即失效。", "Your old QR code and link will stop working immediately.", "Tu código QR y enlace anteriores dejarán de funcionar de inmediato.", "重設後，舊的 QR 碼和連結將立即失效。"),
    "v4_qr_reset_done": ("二维码已重置", "QR code reset", "Código QR restablecido", "QR 碼已重設"),
    "v4_qr_reset_action": ("重置", "Reset", "Restablecer", "重設"),
    # 反馈（FR-032）
    "v4_feedback_category": ("反馈类型", "Category", "Categoría", "回饋類型"),
    "v4_feedback_category_experience": ("使用体验", "Experience", "Experiencia", "使用體驗"),
    "v4_feedback_category_feature": ("功能建议", "Feature request", "Sugerencia", "功能建議"),
    "v4_feedback_category_performance": ("性能问题", "Performance", "Rendimiento", "效能問題"),
    "v4_feedback_category_other": ("其他", "Other", "Otro", "其他"),
    "v4_feedback_screenshots": ("截图（最多 %d 张）", "Screenshots (up to %d)", "Capturas (hasta %d)", "截圖（最多 %d 張）"),
    "v4_feedback_add_screenshot": ("添加截图", "Add screenshot", "Agregar captura", "新增截圖"),
    "v4_feedback_attach_log": ("附带诊断日志", "Attach diagnostic log", "Adjuntar registro de diagnóstico", "附帶診斷日誌"),
    "v4_feedback_attach_log_footer": ("日志已脱敏：不含登录令牌、消息内容和手机号。", "The log is sanitized: no login tokens, message content or phone numbers.", "El registro está depurado: sin tokens de sesión, contenido de mensajes ni números de teléfono.", "日誌已去識別化：不含登入權杖、訊息內容和手機號碼。"),
    "v4_feedback_device_info": ("同时提交应用版本、系统版本和设备型号。", "App version, OS version and device model are included.", "Se incluyen la versión de la app, del sistema y el modelo del dispositivo.", "同時提交應用程式版本、系統版本和裝置型號。"),
    "v4_feedback_submitting": ("正在提交…", "Sending…", "Enviando…", "正在提交…"),
    "v4_feedback_content_too_long": ("反馈内容最多 %d 字", "Feedback can be up to %d characters", "Los comentarios admiten hasta %d caracteres", "回饋內容最多 %d 字"),
    # 举报（FR-033）
    "v4_report_include_recent": ("附带最近 20 条聊天记录", "Include the last 20 messages", "Incluir los últimos 20 mensajes", "附帶最近 20 則聊天記錄"),
    "v4_report_include_recent_footer": ("勾选后截图可不填；记录只提供给审核人员。", "Screenshots become optional. Messages are only shared with moderators.", "Las capturas pasan a ser opcionales. Los mensajes solo se comparten con moderación.", "勾選後截圖可不填；記錄只提供給審核人員。"),
    "v4_report_screenshots_optional": ("截图（可选）", "Screenshots (optional)", "Capturas (opcional)", "截圖（可選）"),
}

LANGS = ["en", "es", "ja", "de", "fr", "ru", "hi", "zh-Hans", "zh-Hant"]


def escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


def value_for(lang, entry):
    zh, en, es = entry[0], entry[1], entry[2]
    zht = entry[3] if len(entry) > 3 else zh
    return {"zh-Hans": zh, "zh-Hant": zht, "es": es}.get(lang, en)


def load_extra():
    """合并同目录 gaps_strings_*.py 里的 `STRINGS`（按模块分文件，避免并行编辑冲突）。"""
    import importlib.util
    here = os.path.dirname(os.path.abspath(__file__))
    for name in sorted(os.listdir(here)):
        if not (name.startswith("gaps_strings_") and name.endswith(".py")):
            continue
        spec = importlib.util.spec_from_file_location(name[:-3], os.path.join(here, name))
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        for key, value in module.STRINGS.items():
            if key in STRINGS:
                raise SystemExit(f"duplicate key {key} in {name}")
            STRINGS[key] = value


def main():
    load_extra()
    for lang in LANGS:
        path = os.path.join(ROOT, f"{lang}.lproj", "L10nGaps.strings")
        lines = ["/* 019 消息与隐私补齐。由 ios-app/scripts/l10n/generate_gaps_strings.py 生成，请改脚本后重新生成。 */", ""]
        for key in sorted(STRINGS):
            lines.append(f'"{key}" = "{escape(value_for(lang, STRINGS[key]))}";')
        with open(path, "w", encoding="utf-8") as handle:
            handle.write("\n".join(lines) + "\n")
    print(f"wrote {len(STRINGS)} keys x {len(LANGS)} languages")


if __name__ == "__main__":
    main()
