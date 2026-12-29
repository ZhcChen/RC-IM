"""019 设置页（自动翻译 / 数据与存储 / 反馈 / 隐私例外）补充文案，由 generate_gaps_strings.py 合并。"""

# key: (zh, en, es[, zht])
STRINGS = {
    "v4_auto_translate_hero": (
        "收到的消息自动译成你的语言，原文与译文同时显示；发送的消息可译成对方的语言。",
        "Incoming messages are translated into your language and shown with the original. Messages you send can be translated into the other person's language.",
        "Los mensajes recibidos se traducen a tu idioma y se muestran junto al original. Los que envías pueden traducirse al idioma del contacto.",
        "收到的訊息自動譯成你的語言，原文與譯文同時顯示；傳送的訊息可譯成對方的語言。",
    ),
    "v4_auto_translate_note": (
        "开启端到端加密的会话不提供翻译；译文由机器生成，仅供参考，重要信息请以原文为准。",
        "Translation isn't available in end-to-end encrypted chats. Translations are machine-generated; rely on the original for important information.",
        "La traducción no está disponible en chats con cifrado de extremo a extremo. Las traducciones son automáticas; para información importante, consulta el original.",
        "開啟端對端加密的會話不提供翻譯；譯文由機器產生，僅供參考，重要資訊請以原文為準。",
    ),
    "v4_auto_translate_skip_footer": (
        "这些语言的消息不会自动翻译。",
        "Messages in these languages aren't translated automatically.",
        "Los mensajes en estos idiomas no se traducen automáticamente.",
        "這些語言的訊息不會自動翻譯。",
    ),
}
