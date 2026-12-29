#!/usr/bin/env python3
"""011 T052 iOS 低优先级缺漏补齐的界面文案（9 种语言）→ Resources/<lang>.lproj/L10nPolish.strings。

改文案请改本脚本后重新生成：python3 ios-app/scripts/l10n/generate_polish_strings.py
"""
from pathlib import Path

LANGS = ["zh-Hans", "zh-Hant", "en", "es", "fr", "de", "ja", "ru", "hi"]

STRINGS = {
    # 撤回占位（原型 render.js 撤回分支）
    "v4_recalled_by_you": {
        "zh-Hans": "你撤回了一条消息", "zh-Hant": "你收回了一則訊息", "en": "You recalled a message",
        "es": "Retiraste un mensaje", "fr": "Vous avez retiré un message", "de": "Du hast eine Nachricht zurückgerufen",
        "ja": "メッセージの送信を取り消しました", "ru": "Вы отозвали сообщение", "hi": "आपने एक संदेश वापस लिया",
    },
    "v4_recalled_by_name": {
        "zh-Hans": "%@撤回了一条消息", "zh-Hant": "%@收回了一則訊息", "en": "%@ recalled a message",
        "es": "%@ retiró un mensaje", "fr": "%@ a retiré un message", "de": "%@ hat eine Nachricht zurückgerufen",
        "ja": "%@がメッセージの送信を取り消しました", "ru": "%@ отозвал(а) сообщение", "hi": "%@ ने एक संदेश वापस लिया",
    },
    # 发送者名为空时的整句兜底（审查发现 12：不再借用句中用词“对方”，西 / 法 / 德句首大写）
    "v4_recalled_by_someone": {
        "zh-Hans": "对方撤回了一条消息", "zh-Hant": "對方收回了一則訊息", "en": "Someone recalled a message",
        "es": "Alguien retiró un mensaje", "fr": "Quelqu'un a retiré un message",
        "de": "Jemand hat eine Nachricht zurückgerufen", "ja": "相手がメッセージの送信を取り消しました",
        "ru": "Собеседник отозвал сообщение", "hi": "किसी ने एक संदेश वापस लिया",
    },
    "v4_recall_reedit": {
        "zh-Hans": "重新编辑", "zh-Hant": "重新編輯", "en": "Edit again", "es": "Volver a editar",
        "fr": "Modifier à nouveau", "de": "Erneut bearbeiten", "ja": "再編集", "ru": "Изменить снова",
        "hi": "फिर से संपादित करें",
    },
    # 空会话卡片（原型 chat.js .chat-empty）
    "v4_chat_empty_greet": {
        "zh-Hans": "发送问候", "zh-Hant": "傳送問候", "en": "Send a greeting", "es": "Enviar un saludo",
        "fr": "Envoyer un salut", "de": "Gruß senden", "ja": "あいさつを送る", "ru": "Отправить приветствие",
        "hi": "अभिवादन भेजें",
    },
    "v4_chat_empty_greet_hint": {
        "zh-Hans": "发送一条消息，或点按上方的问候表情开始聊天。",
        "zh-Hant": "傳送一則訊息，或點按上方的問候表情開始聊天。",
        "en": "Send a message, or tap the greeting above to start chatting.",
        "es": "Envía un mensaje o toca el saludo de arriba para empezar a chatear.",
        "fr": "Envoyez un message ou touchez le salut ci-dessus pour commencer.",
        "de": "Sende eine Nachricht oder tippe oben auf den Gruß, um zu beginnen.",
        "ja": "メッセージを送るか、上のあいさつをタップして会話を始めましょう。",
        "ru": "Отправьте сообщение или нажмите на приветствие выше, чтобы начать чат.",
        "hi": "संदेश भेजें, या बातचीत शुरू करने के लिए ऊपर दिए अभिवादन पर टैप करें।",
    },
    "v4_chat_empty_saved_hint": {
        "zh-Hans": "把消息转发到这里，或直接发送备忘内容。",
        "zh-Hant": "把訊息轉傳到這裡，或直接傳送備忘內容。",
        "en": "Forward messages here, or send yourself a note.",
        "es": "Reenvía mensajes aquí o envíate una nota.",
        "fr": "Transférez des messages ici ou envoyez-vous une note.",
        "de": "Leite Nachrichten hierher weiter oder sende dir eine Notiz.",
        "ja": "ここにメッセージを転送するか、メモを送信しましょう。",
        "ru": "Пересылайте сюда сообщения или отправьте себе заметку.",
        "hi": "संदेश यहाँ फ़ॉरवर्ड करें, या खुद को एक नोट भेजें।",
    },
    # 媒体预览“更多”（原型 chat.js mediaView）
    "v4_media_copy_image": {
        "zh-Hans": "复制图片", "zh-Hant": "複製圖片", "en": "Copy image", "es": "Copiar imagen",
        "fr": "Copier l'image", "de": "Bild kopieren", "ja": "画像をコピー", "ru": "Копировать изображение",
        "hi": "छवि कॉपी करें",
    },
    "v4_media_image_copied": {
        "zh-Hans": "已复制图片", "zh-Hant": "已複製圖片", "en": "Image copied", "es": "Imagen copiada",
        "fr": "Image copiée", "de": "Bild kopiert", "ja": "画像をコピーしました", "ru": "Изображение скопировано",
        "hi": "छवि कॉपी हो गई",
    },
    "v4_media_copy_failed": {
        "zh-Hans": "无法复制这张图片", "zh-Hant": "無法複製這張圖片", "en": "Couldn't copy this image",
        "es": "No se pudo copiar esta imagen", "fr": "Impossible de copier cette image",
        "de": "Dieses Bild konnte nicht kopiert werden", "ja": "この画像をコピーできませんでした",
        "ru": "Не удалось скопировать изображение", "hi": "यह छवि कॉपी नहीं हो सकी",
    },
    # 相册消息删除确认（审查发现 7：预览里删一张会删整组）
    "v4_delete_album_note": {
        "zh-Hans": "这是一组 %d 张图片或视频，将删除整组。", "zh-Hant": "這是一組 %d 張圖片或影片，將刪除整組。",
        "en": "This is an album of %d photos or videos. The whole album will be deleted.",
        "es": "Es un álbum de %d fotos o vídeos. Se eliminará el álbum completo.",
        "fr": "C'est un album de %d photos ou vidéos. L'album entier sera supprimé.",
        "de": "Dies ist ein Album mit %d Fotos oder Videos. Das ganze Album wird gelöscht.",
        "ja": "%d 件の写真・動画のアルバムです。アルバム全体が削除されます。",
        "ru": "Это альбом из %d фото или видео. Будет удалён весь альбом.",
        "hi": "यह %d फ़ोटो या वीडियो का एल्बम है। पूरा एल्बम हटा दिया जाएगा।",
    },
    # 退出登录进行中（审查发现 11：撤销本机会话最长约 5 秒）
    "v4_logging_out": {
        "zh-Hans": "正在退出…", "zh-Hant": "正在登出…", "en": "Logging out…", "es": "Cerrando sesión…",
        "fr": "Déconnexion…", "de": "Abmeldung läuft…", "ja": "ログアウトしています…", "ru": "Выход…",
        "hi": "लॉग आउट हो रहा है…",
    },
    # 会话列表草稿前缀（同 macOS chats.row.draft_prefix）
    "v4_chat_draft_prefix": {
        "zh-Hans": "[草稿]", "zh-Hant": "[草稿]", "en": "[Draft]", "es": "[Borrador]", "fr": "[Brouillon]",
        "de": "[Entwurf]", "ja": "[下書き]", "ru": "[Черновик]", "hi": "[ड्राफ़्ट]",
    },
}


def escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def main() -> None:
    root = Path(__file__).resolve().parents[2] / "Sources" / "RedCodeFeatures" / "Resources"
    for lang in LANGS:
        lines = [
            "/* 011 T052 iOS 低优先级缺漏补齐。由 ios-app/scripts/l10n/generate_polish_strings.py 生成，请改脚本后重新生成。 */",
            "",
        ]
        for key in sorted(STRINGS):
            value = STRINGS[key][lang]
            lines.append(f'"{key}" = "{escape(value)}";')
        (root / f"{lang}.lproj" / "L10nPolish.strings").write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
