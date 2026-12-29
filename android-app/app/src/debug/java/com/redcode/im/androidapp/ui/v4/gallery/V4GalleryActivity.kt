package com.redcode.im.androidapp.ui.v4.gallery

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.AppLocaleContext
import com.redcode.im.androidapp.ui.theme.V4Tokens
import com.redcode.im.androidapp.ui.v4.V4Accents
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Badge
import com.redcode.im.androidapp.ui.v4.V4BottomBar
import com.redcode.im.androidapp.ui.v4.V4BottomBarItem
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4ButtonSize
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4FontScale
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentContent
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentStyle
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4Sheet
import com.redcode.im.androidapp.ui.v4.V4SheetAction
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Switch
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ThemeMode
import com.redcode.im.androidapp.ui.v4.V4Toast
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.rememberV4GlassState
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import com.redcode.im.androidapp.ui.v4.v4GlassSource
import com.redcode.im.androidapp.ui.v4.v4GlassSupportsBlur
import com.redcode.im.androidapp.ui.v4.v4SegmentSwipe

/**
 * v4 组件预览页（仅 debug 构建）。用于对照 `ui-v4/mobile/app.html` 截图，不接业务数据。
 *
 * 启动：`adb shell am start -n com.imchatly.redcodeim/com.redcode.im.androidapp.ui.v4.gallery.V4GalleryActivity`
 * 可选参数：`--es theme light|dark`、`--es accent <主色 id>`、`--es font small|standard|large|extra_large`、
 * `--es page components|settings|chats|sheet|states|fonts|system|language|settings-root`（system 另带 `--es sys <场景>`，见 V4SystemGallery.kt；
 * language / settings-root 另带 `--es lang <languageTag>`，按该界面语言渲染真实的语言页 / 设置首页）。
 * 预览页的外观只存在内存里，不写入正式偏好（不影响设备上已有的应用数据）。
 */
class V4GalleryActivity : ComponentActivity() {
    override fun attachBaseContext(newBase: android.content.Context) {
        super.attachBaseContext(AppLocaleContext.wrap(newBase))
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        val initial = V4Appearance(
            themeMode = when (intent.getStringExtra("theme")) {
                "dark" -> V4ThemeMode.Dark
                "light" -> V4ThemeMode.Light
                else -> V4ThemeMode.Light
            },
            accentId = V4Accents.normalize(intent.getStringExtra("accent")),
            fontScale = V4FontScale.fromPersisted(intent.getStringExtra("font")),
        )
        val page = intent.getStringExtra("page") ?: "components"
        setContent {
            var appearance by remember { mutableStateOf(initial) }
            V4Theme(appearance = appearance) {
                // 状态栏 / 导航栏图标颜色跟随 v4 主题（而不是系统深浅色）。
                val dark = V4Theme.colors.isDark
                LaunchedEffect(dark) {
                    val style = if (dark) {
                        SystemBarStyle.dark(android.graphics.Color.TRANSPARENT)
                    } else {
                        SystemBarStyle.light(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT)
                    }
                    enableEdgeToEdge(statusBarStyle = style, navigationBarStyle = style)
                }
                when (page) {
                    "settings" -> SettingsPage(sheetOpen = false)
                    "sheet" -> SettingsPage(sheetOpen = true)
                    "chats" -> ChatsPage()
                    "states" -> StatesPage()
                    "fonts" -> FontsPage()
                    // 界面语言证据（011 FR-030）：`--es lang <languageTag>`，如 zh-TW；页面状态只在内存。
                    "language", "settings-root" -> {
                        val initialLanguage = com.redcode.im.androidapp.core.model.AppLanguage.fromPersisted(intent.getStringExtra("lang"))
                        var language by remember { mutableStateOf(initialLanguage) }
                        com.redcode.im.androidapp.ui.i18n.AppLocalization(language = language) {
                            if (page == "language") {
                                com.redcode.im.androidapp.feature.settings.v4.V4LanguagePage(selected = language, onSelect = { language = it }, onBack = {})
                            } else {
                                com.redcode.im.androidapp.feature.settings.v4.V4SettingsRootPage(
                                    foldersSupported = true,
                                    folderCount = 2,
                                    deviceCount = 2,
                                    appearanceSummary = "",
                                    languageSummary = com.redcode.im.androidapp.ui.i18n.appLanguageName(language),
                                    topBar = null,
                                    bottomInset = 0.dp,
                                    onOpen = {},
                                    onLogout = {},
                                )
                            }
                        }
                    }
                    "system" ->
                        com.redcode.im.androidapp.ui.i18n.AppLocalization(language = com.redcode.im.androidapp.core.model.AppLanguage.Default) {
                            SystemGalleryPage(intent.getStringExtra("sys") ?: "boot")
                        }
                    else -> ComponentsPage(appearance) { appearance = it }
                }
            }
        }
    }
}

private val demoNames = listOf("Ana López", "Miguel Torres", "Carlos Ruiz", "Sofía Díaz", "Jorge Pérez", "Lucía Gómez", "Equipo Ventas")

private fun bottomItems(): List<V4BottomBarItem> = listOf(
    V4BottomBarItem("chats", "Chats", icon = R.drawable.v4_ic_chats, badge = "12"),
    V4BottomBarItem("contacts", "Contactos", icon = R.drawable.v4_ic_user),
    V4BottomBarItem("settings", "Ajustes", icon = R.drawable.v4_ic_settings),
    V4BottomBarItem("profile", "Yo", avatarName = "Carlos Méndez", avatarColorIndex = 2),
)

/** 设置页（对照原型 `#settings`）：分组顶栏 + 彩色图标分组 + 悬浮玻璃底栏。 */
@Composable
private fun SettingsPage(sheetOpen: Boolean) {
    val colors = V4Theme.colors
    val glass = rememberV4GlassState()
    val scroll = rememberScrollState()
    val scrolled by remember { derivedStateOf { scroll.value > 0 } }
    var tab by remember { mutableStateOf("settings") }
    var sheet by remember { mutableStateOf(sheetOpen) }
    Box(
        Modifier
            .fillMaxSize()
            .background(colors.groupedBackground),
    ) {
        Column(
            Modifier
                .fillMaxSize()
                .v4GlassSource(glass)
                .background(colors.groupedBackground)
                .statusBarsPadding()
                .padding(top = 56.dp)
                .verticalScroll(scroll),
        ) {
            Spacer(Modifier.height(8.dp))
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_star, V4IconTint.Purple, "Mensajes guardados")
                V4SettingsRow(R.drawable.v4_ic_devices, V4IconTint.Orange, "Dispositivos", trailing = V4RowTrailing.Value("3", chevron = true), divider = true)
            }
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_bell, V4IconTint.Red, "Notificaciones y sonidos")
                V4SettingsRow(R.drawable.v4_ic_lock, V4IconTint.Gray, "Privacidad y seguridad", divider = true)
                V4SettingsRow(R.drawable.v4_ic_data, V4IconTint.Green, "Datos y almacenamiento", divider = true)
                V4SettingsRow(R.drawable.v4_ic_palette, V4IconTint.Teal, "Apariencia", trailing = V4RowTrailing.Value(stringResource(if (colors.isDark) R.string.v4_theme_dark else R.string.v4_theme_light), chevron = true), divider = true)
                V4SettingsRow(R.drawable.v4_ic_folder, V4IconTint.Indigo, "Carpetas de chat", divider = true)
                V4SettingsRow(R.drawable.v4_ic_globe, V4IconTint.Purple, "Idioma", trailing = V4RowTrailing.Value("Español", chevron = true), divider = true)
                V4SettingsRow(R.drawable.v4_ic_translate, V4IconTint.Blue, "Traducción automática", trailing = V4RowTrailing.Value("Activada", chevron = true), divider = true)
            }
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_help, V4IconTint.Orange, "Ayuda y comentarios")
                V4SettingsRow(R.drawable.v4_ic_info, V4IconTint.Teal, "Acerca de Chatly", trailing = V4RowTrailing.Value("v4.0.0", chevron = true), divider = true)
            }
            V4Section {
                CenterDangerRow("Cerrar sesión") { sheet = true }
            }
            Spacer(Modifier.height(96.dp))
        }
        Box(Modifier.statusBarsPadding()) {
            V4TopBar(title = "Ajustes", style = V4TopBarStyle.Grouped, scrolled = scrolled, glassState = glass)
        }
        V4BottomBar(bottomItems(), tab, { tab = it }, Modifier.align(Alignment.BottomCenter).navigationBarsPadding(), glassState = glass)
        V4ActionSheet(
            visible = sheet,
            title = "¿Cerrar sesión en este dispositivo?",
            actions = listOf(V4SheetAction("Cerrar sesión", danger = true) {}),
            onDismiss = { sheet = false },
        )
    }
}

@Composable
private fun CenterDangerRow(label: String, onClick: () -> Unit) {
    Box(
        Modifier
            .fillMaxWidth()
            .height(46.dp)
            .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, style = V4Theme.typography.md, color = V4Theme.colors.danger)
    }
}

/** 会话列表外壳（对照原型 `#chats`）：顶栏圆钮、搜索框、分段、头像与角标、悬浮底栏（列表从玻璃下滚过）。 */
@Composable
private fun ChatsPage() {
    val colors = V4Theme.colors
    val glass = rememberV4GlassState()
    var tab by remember { mutableStateOf("chats") }
    var seg by remember { mutableIntStateOf(0) }
    var query by remember { mutableStateOf("") }
    val scroll = rememberScrollState()
    val scrolled by remember { derivedStateOf { scroll.value > 0 } }
    Box(Modifier.fillMaxSize().background(colors.bg)) {
        Column(
            Modifier
                .fillMaxSize()
                .v4GlassSource(glass)
                .background(colors.bg)
                .statusBarsPadding()
                .padding(top = 56.dp)
                .verticalScroll(scroll),
        ) {
            V4SearchField(query, { query = it }, Modifier.padding(start = 16.dp, end = 16.dp, bottom = 6.dp), placeholder = "Buscar")
            V4SegmentedControl(
                items = listOf(V4SegmentItem("Todos", "12"), V4SegmentItem("Privados"), V4SegmentItem("Grupos", "3")),
                selectedIndex = seg,
                onSelect = { seg = it },
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 10.dp),
            )
            Column(Modifier.v4SegmentSwipe(seg, 3) { seg = it }) {
                repeat(3) { round ->
                    demoNames.forEachIndexed { i, name ->
                        val idx = round * demoNames.size + i
                        V4ListRow(
                            label = name,
                            subtitle = if (i % 2 == 0) "¿Ya salió mi pedido? 📦" else "Sí, la guía es MX7781203",
                            leading = { V4Avatar(name, size = 54.dp, colorIndex = idx % 7, online = i == 0) },
                            trailing = null,
                            divider = idx > 0,
                            dividerInset = 76.dp,
                        )
                    }
                }
            }
            Spacer(Modifier.height(96.dp))
        }
        Box(Modifier.statusBarsPadding()) {
            V4TopBar(
                title = "Chats",
                scrolled = scrolled,
                glassState = glass,
                navigation = { V4RoundButton(onClick = {}, text = "Editar") },
                actions = {
                    V4RoundButton(onClick = {}, icon = R.drawable.v4_ic_edit, contentDescription = null)
                },
            )
        }
        V4BottomBar(bottomItems(), tab, { tab = it }, Modifier.align(Alignment.BottomCenter).navigationBarsPadding(), glassState = glass)
    }
}

@Composable
private fun StatesPage() {
    val colors = V4Theme.colors
    Column(
        Modifier
            .fillMaxSize()
            .background(colors.bg)
            .statusBarsPadding()
            .verticalScroll(rememberScrollState()),
    ) {
        V4TopBar(title = "Estados", navigation = { V4BackButton(onClick = {}) }, bordered = true)
        V4EmptyState(title = "Aún no hay grupos", icon = R.drawable.v4_ic_users, text = "Crea un grupo o únete con un enlace de invitación.", actionLabel = "Crear grupo", onAction = {})
        V4ErrorState(title = "No se pudo cargar", text = "Revisa tu conexión e inténtalo de nuevo.", onRetry = {})
        V4Loading()
    }
}

/** 字号档位对照（原型“外观 → 聊天字号”预览气泡）。 */
@Composable
private fun FontsPage() {
    val colors = V4Theme.colors
    Column(
        Modifier
            .fillMaxSize()
            .background(colors.groupedBackground)
            .statusBarsPadding()
            .verticalScroll(rememberScrollState()),
    ) {
        V4TopBar(title = "Tamaño de letra", style = V4TopBarStyle.Grouped, navigation = { V4BackButton(onClick = {}) })
        V4FontScale.entries.forEach { scale ->
            V4Theme(appearance = V4Theme.appearance.copy(fontScale = scale), darkTheme = colors.isDark) {
                V4Section(title = stringResource(scale.labelRes) + " · " + scale.messageSp + "sp") { BubblePreview() }
            }
        }
    }
}

@Composable
private fun BubblePreview() {
    val colors = V4Theme.colors
    val type = V4Theme.typography
    Column(
        Modifier
            .fillMaxWidth()
            .background(colors.wallpaperA)
            .padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        Box(
            Modifier
                .background(colors.bubbleIn, RoundedCornerShape(18.dp))
                .padding(horizontal = 12.dp, vertical = 7.dp),
        ) {
            Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Hola, ¿ya salió mi pedido? 📦", style = type.message, color = colors.text)
                Text("10:24", style = type.messageMeta, color = colors.bubbleInMeta)
            }
        }
        Box(
            Modifier
                .align(Alignment.End)
                .background(colors.bubbleOut, RoundedCornerShape(18.dp))
                .padding(horizontal = 12.dp, vertical = 7.dp),
        ) {
            Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Sí, la guía es MX7781203 🙌", style = type.message, color = colors.text)
                Text("10:25", style = type.messageMeta, color = colors.bubbleOutMeta)
            }
        }
    }
}

/** 全部组件一页（含主题 / 主色 / 字号切换）。 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ComponentsPage(appearance: V4Appearance, onAppearance: (V4Appearance) -> Unit) {
    val colors = V4Theme.colors
    val toast = rememberV4ToastState()
    val glass = rememberV4GlassState()
    var actionSheet by remember { mutableStateOf(false) }
    var panelSheet by remember { mutableStateOf(false) }
    var pillSeg by remember { mutableIntStateOf(0) }
    var lineSeg by remember { mutableIntStateOf(0) }
    var switchOn by remember { mutableStateOf(true) }
    var switchOff by remember { mutableStateOf(false) }
    var query by remember { mutableStateOf("") }
    var tab by remember { mutableStateOf("chats") }
    val scroll = rememberScrollState()
    val scrolled by remember { derivedStateOf { scroll.value > 0 } }
    Box(Modifier.fillMaxSize().background(colors.groupedBackground)) {
        Column(
            Modifier
                .fillMaxSize()
                .v4GlassSource(glass)
                .background(colors.groupedBackground)
                .statusBarsPadding()
                .padding(top = 56.dp)
                .verticalScroll(scroll),
        ) {
            V4Section(title = "Tema") {
                V4SegmentedControl(
                    items = listOf(V4SegmentItem(stringResource(R.string.v4_theme_light)), V4SegmentItem(stringResource(R.string.v4_theme_dark))),
                    selectedIndex = if (colors.isDark) 1 else 0,
                    onSelect = { onAppearance(appearance.copy(themeMode = if (it == 1) V4ThemeMode.Dark else V4ThemeMode.Light)) },
                    modifier = Modifier.padding(12.dp),
                )
            }
            V4Section(title = "Color principal", footer = stringResource(V4Accents.nameRes(appearance.accentId))) {
                FlowRow(Modifier.padding(12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    V4Tokens.Accents.forEach { accent ->
                        val on = accent.id == colors.accentId
                        val swatch = if (colors.isDark) accent.dark.accent else accent.light.accent
                        Box(
                            Modifier
                                .size(34.dp)
                                .background(swatch, CircleShape)
                                .then(if (on) Modifier.border(3.dp, colors.bg, CircleShape) else Modifier)
                                .clickable { onAppearance(appearance.copy(accentId = accent.id)) },
                            contentAlignment = Alignment.Center,
                        ) {
                            if (on) V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 20.dp, tint = Color.White)
                        }
                    }
                }
            }
            V4Section(title = "Tamaño de letra") {
                V4SegmentedControl(
                    items = V4FontScale.entries.map { V4SegmentItem(stringResource(it.labelRes)) },
                    selectedIndex = appearance.fontScale.ordinal,
                    onSelect = { onAppearance(appearance.copy(fontScale = V4FontScale.entries[it])) },
                    modifier = Modifier.padding(12.dp),
                )
                BubblePreview()
            }
            V4Section(title = "Barra superior") {
                V4TopBar(
                    title = "Ana López",
                    subtitle = "en línea",
                    subtitleAccent = true,
                    navigation = { V4BackButton(onClick = {}, count = "12") },
                    actions = { V4RoundButton(onClick = {}, icon = R.drawable.v4_ic_search, contentDescription = null); V4RoundButton(onClick = {}, icon = R.drawable.v4_ic_more, contentDescription = null) },
                )
                V4TopBar(title = "Ajustes", style = V4TopBarStyle.Grouped, navigation = { V4BackButton(onClick = {}) }, actions = { V4RoundButton(onClick = {}, text = "Editar") }, bordered = true)
            }
            V4Section(title = "Segmentos") {
                V4SegmentedControl(
                    items = listOf(V4SegmentItem("Recibidas", "3"), V4SegmentItem("Enviadas")),
                    selectedIndex = pillSeg,
                    onSelect = { pillSeg = it },
                    modifier = Modifier.padding(12.dp),
                )
                V4SegmentedControl(
                    items = listOf(V4SegmentItem("Multimedia"), V4SegmentItem("Archivos"), V4SegmentItem("Enlaces"), V4SegmentItem("Grupos")),
                    selectedIndex = lineSeg,
                    onSelect = { lineSeg = it },
                    style = V4SegmentStyle.Underline,
                )
                V4SegmentContent(lineSeg, Modifier.v4SegmentSwipe(lineSeg, 4) { lineSeg = it }) { index ->
                    Text(
                        "Contenido ${index + 1} · desliza para cambiar",
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        modifier = Modifier.fillMaxWidth().padding(16.dp),
                    )
                }
            }
            V4Section(title = "Filas", footer = "Las filas con icono separan desde 56 dp.") {
                V4SettingsRow(R.drawable.v4_ic_bell, V4IconTint.Red, "Notificaciones", subtitle = "Sonido y vibración")
                V4SettingsRow(R.drawable.v4_ic_moon, V4IconTint.Indigo, "Modo oscuro", trailing = V4RowTrailing.Switch(switchOn) { switchOn = it }, divider = true)
                V4SettingsRow(R.drawable.v4_ic_globe, V4IconTint.Purple, "Idioma", trailing = V4RowTrailing.Value("Español", chevron = true), divider = true)
                V4ListRow("Confirmación de lectura", trailing = V4RowTrailing.Check(true), divider = true)
                V4ListRow("Último acceso", trailing = V4RowTrailing.Check(false), divider = true)
                V4ListRow("Añadir miembros", tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_user_plus, null, tint = colors.accent) }, divider = true)
                V4ListRow("Salir del grupo", tone = V4RowTone.Danger, divider = true)
            }
            V4Section(title = "Interruptores") {
                Row(Modifier.padding(14.dp), horizontalArrangement = Arrangement.spacedBy(16.dp), verticalAlignment = Alignment.CenterVertically) {
                    V4Switch(switchOn, { switchOn = it })
                    V4Switch(switchOff, { switchOff = it })
                    V4Switch(true, null, enabled = false)
                }
            }
            V4Section(title = "Avatares y contadores") {
                FlowRow(Modifier.padding(14.dp), horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    (0 until 7).forEach { i -> V4Avatar(demoNames[i], size = 42.dp, colorIndex = i, online = i == 0) }
                    V4Avatar("Guardados", size = 42.dp, saved = true)
                }
                Row(Modifier.padding(start = 14.dp, end = 14.dp, bottom = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    V4Badge("3")
                    V4Badge("128")
                    V4Badge("9", muted = true)
                    V4Badge("12", small = true)
                    V4Badge("5", small = true, muted = true)
                }
            }
            V4Section(title = "Botones") {
                Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        V4Button("Principal", {})
                        V4Button("Secundario", {}, kind = V4ButtonKind.Secondary)
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        V4Button("Eliminar", {}, kind = V4ButtonKind.Danger)
                        V4Button("Texto", {}, kind = V4ButtonKind.Text)
                        V4Button("Inactivo", {}, enabled = false)
                    }
                    V4Button("Abrir menú", { actionSheet = true }, size = V4ButtonSize.Large, modifier = Modifier.fillMaxWidth())
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        V4Button("Panel", { panelSheet = true }, kind = V4ButtonKind.Secondary)
                        V4Button("Aviso", { toast.show("Enlace copiado") }, kind = V4ButtonKind.Secondary)
                    }
                }
            }
            V4Section(title = "Búsqueda y avisos") {
                V4SearchField(query, { query = it }, Modifier.padding(14.dp))
                Box(Modifier.fillMaxWidth().padding(bottom = 14.dp), contentAlignment = Alignment.Center) { V4Toast("Enlace copiado") }
            }
            V4Section(title = "Iconos 16 / 20 / 24 dp") {
                listOf(16.dp, 20.dp, 24.dp).forEach { size ->
                    Row(Modifier.padding(horizontal = 14.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(14.dp), verticalAlignment = Alignment.CenterVertically) {
                        Text("${size.value.toInt()}", style = V4Theme.typography.xs, color = colors.textTertiary, modifier = Modifier.width(18.dp))
                        listOf(R.drawable.v4_ic_search, R.drawable.v4_ic_bell, R.drawable.v4_ic_settings, R.drawable.v4_ic_user, R.drawable.v4_ic_trash, R.drawable.v4_ic_translate, R.drawable.v4_ic_camera, R.drawable.v4_ic_next).forEach {
                            V4Icon(it, null, size = size, tint = colors.text)
                        }
                    }
                }
            }
            V4Section(title = "Estados") {
                V4EmptyState(title = "Sin solicitudes", icon = R.drawable.v4_ic_user_plus, text = "Las solicitudes de amistad aparecerán aquí.")
                V4ErrorState(title = "Error de red", text = "Inténtalo de nuevo.", onRetry = {})
                Row(Modifier.padding(14.dp), horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.CenterVertically) {
                    V4Spinner()
                    V4Loading(Modifier.weight(1f))
                }
            }
            Text(
                "Vidrio: " + if (v4GlassSupportsBlur()) "desenfoque en tiempo real (API 31+)" else "aproximación opaca (API < 31)",
                style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Medium),
                color = colors.textSecondary,
                modifier = Modifier.padding(horizontal = 32.dp),
            )
            Spacer(Modifier.height(110.dp))
        }
        Box(Modifier.statusBarsPadding()) {
            V4TopBar(
                title = "Componentes v4",
                subtitle = stringResource(V4Accents.nameRes(appearance.accentId)) + " · " + stringResource(appearance.fontScale.labelRes),
                style = V4TopBarStyle.Grouped,
                scrolled = scrolled,
                glassState = glass,
                navigation = { V4BackButton(onClick = {}) },
                actions = { V4RoundButton(onClick = { actionSheet = true }, icon = R.drawable.v4_ic_more, contentDescription = null) },
            )
        }
        V4BottomBar(bottomItems(), tab, { tab = it }, Modifier.align(Alignment.BottomCenter).navigationBarsPadding(), glassState = glass)
        V4Sheet(visible = panelSheet, onDismiss = { panelSheet = false }, title = "Adjuntar") {
            V4ListRow("Galería", leading = { V4Icon(R.drawable.v4_ic_image, null, tint = colors.accent) }) { panelSheet = false }
            V4ListRow("Archivo", leading = { V4Icon(R.drawable.v4_ic_file, null, tint = colors.accent) }, divider = true) { panelSheet = false }
            V4ListRow("Encuesta", leading = { V4Icon(R.drawable.v4_ic_poll, null, tint = colors.accent) }, divider = true) { panelSheet = false }
            Spacer(Modifier.height(24.dp))
        }
        V4ActionSheet(
            visible = actionSheet,
            title = "Ana López",
            actions = listOf(
                V4SheetAction("Fijar", R.drawable.v4_ic_pin) {},
                V4SheetAction("Silenciar", R.drawable.v4_ic_mute) {},
                V4SheetAction("Eliminar chat", R.drawable.v4_ic_trash, danger = true) {},
            ),
            onDismiss = { actionSheet = false },
        )
        V4ToastHost(toast)
    }
}
