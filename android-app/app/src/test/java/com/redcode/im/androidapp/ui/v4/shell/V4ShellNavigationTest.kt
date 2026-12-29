package com.redcode.im.androidapp.ui.v4.shell

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.theme.V4Tokens
import com.redcode.im.androidapp.ui.v4.InMemoryV4AppearanceStore
import com.redcode.im.androidapp.ui.v4.V4Accents
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4FontScale
import com.redcode.im.androidapp.ui.v4.V4ThemeMode
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.v4Typography
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** v4 导航外壳的纯逻辑（011 T026）：Tab 定义、“+”菜单、v3 入口迁移、系统栏图标、外观偏好到壳。 */
class V4ShellNavigationTest {
    // ---------- Tab 定义 ----------

    @Test
    fun tabs_areChatsContactsSettingsProfile_inPrototypeOrder() {
        assertEquals(listOf("chats", "contacts", "settings", "profile"), V4ShellTab.entries.map { it.key })
        assertEquals(listOf("Chats", "Contacts", "Settings", "Mine"), V4ShellTab.entries.map { it.name })
        assertFalse("“发现”Tab 已取消", V4ShellTab.entries.any { it.name.equals("Discover", ignoreCase = true) })
        assertEquals(V4ShellTab.Chats, V4ShellTab.Default)
        assertEquals(V4ShellTab.Settings, V4ShellTab.fromKey("settings"))
        assertEquals(V4ShellTab.Mine, V4ShellTab.fromKey("profile"))
        assertEquals(V4ShellTab.Chats, V4ShellTab.fromKey("discover"))
        assertEquals(V4ShellTab.Chats, V4ShellTab.fromKey(null))
    }

    @Test
    fun tabs_iconsLabelsAndTopBarStyleFollowPrototype() {
        assertEquals(R.drawable.v4_ic_chats, V4ShellTab.Chats.iconRes)
        assertEquals(R.drawable.v4_ic_user, V4ShellTab.Contacts.iconRes)
        assertEquals(R.drawable.v4_ic_settings, V4ShellTab.Settings.iconRes)
        // “我的”用自己的头像作图标。
        assertNull(V4ShellTab.Mine.iconRes)
        assertEquals(listOf(V4ShellTab.Mine), V4ShellTab.entries.filter { it.usesAvatarIcon })
        assertEquals(4, V4ShellTab.entries.map { it.labelRes }.toSet().size)
        // 聊天、联系人白底顶栏；设置、我的分组底色；“我的”顶栏不显示标题。
        assertEquals(V4TopBarStyle.Plain, V4ShellTab.Chats.topBarStyle)
        assertEquals(V4TopBarStyle.Plain, V4ShellTab.Contacts.topBarStyle)
        assertEquals(V4TopBarStyle.Grouped, V4ShellTab.Settings.topBarStyle)
        assertEquals(V4TopBarStyle.Grouped, V4ShellTab.Mine.topBarStyle)
        assertEquals(listOf(V4ShellTab.Mine), V4ShellTab.entries.filterNot { it.showsTitle })
        assertEquals(
            listOf("bottom-tab-Chats", "bottom-tab-Contacts", "bottom-tab-Settings", "bottom-tab-Mine"),
            V4ShellTab.entries.map { it.testTag },
        )
    }

    @Test
    fun bottomBarItems_carryBadgesAvatarAndLabels() {
        val items = v4ShellBottomBarItems(
            label = { "L-${it.key}" },
            badgeCounts = mapOf(V4ShellTab.Chats to 5, V4ShellTab.Contacts to 120, V4ShellTab.Settings to 0),
            meName = "Carlos Méndez",
        )
        assertEquals(listOf("chats", "contacts", "settings", "profile"), items.map { it.key })
        assertEquals(listOf("L-chats", "L-contacts", "L-settings", "L-profile"), items.map { it.label })
        // 聊天未读角标；联系人待处理角标（v3 已有能力）；0 不显示；超过 99 显示 99+。
        assertEquals(listOf("5", "99+", null, null), items.map { it.badge })
        assertEquals(listOf(null, null, null, "Carlos Méndez"), items.map { it.avatarName })
        assertEquals(listOf(R.drawable.v4_ic_chats, R.drawable.v4_ic_user, R.drawable.v4_ic_settings, null), items.map { it.icon })
        assertEquals(V4ShellTab.entries.map { it.testTag }, items.map { it.testTag })
        // 没有昵称时头像项仍然存在（占位），不会退化成没有图标的项。
        val blank = v4ShellBottomBarItems({ it.key }, emptyMap(), meName = " ")
        assertFalse(blank.last().avatarName.isNullOrBlank())
        assertTrue(blank.all { it.badge == null })
    }

    @Test
    fun badgeLabel_hidesZeroAndCapsAt99() {
        assertNull(v4ShellBadgeLabel(0))
        assertNull(v4ShellBadgeLabel(-3))
        assertEquals("1", v4ShellBadgeLabel(1))
        assertEquals("99", v4ShellBadgeLabel(99))
        assertEquals("99+", v4ShellBadgeLabel(100))
    }

    // ---------- “+”菜单 ----------

    @Test
    fun plusMenu_matchesPrototypeOrderAndIcons() {
        // 原型 pages/chatlist.js openPlus()：新建聊天 / 新建群组 / 添加好友 / 扫一扫
        assertEquals(
            listOf(V4PlusMenuAction.NewChat, V4PlusMenuAction.NewGroup, V4PlusMenuAction.AddFriend, V4PlusMenuAction.Scan),
            V4PlusMenuAction.entries.toList(),
        )
        assertEquals(
            listOf(R.drawable.v4_ic_pencil, R.drawable.v4_ic_users, R.drawable.v4_ic_user_plus, R.drawable.v4_ic_scan),
            V4PlusMenuAction.entries.map { it.iconRes },
        )
        assertEquals(
            listOf(R.string.v4_nav_new_chat, R.string.v4_nav_new_group, R.string.add_friend, R.string.scan),
            V4PlusMenuAction.entries.map { it.labelRes },
        )
        assertEquals(4, V4PlusMenuAction.entries.map { it.testTag }.toSet().size)
        // v3 会话页菜单的测试标签沿用，已有界面测试的选择器不变。
        assertEquals("chat-list-add-friend", V4PlusMenuAction.AddFriend.testTag)
        assertEquals("chat-list-create-group", V4PlusMenuAction.NewGroup.testTag)
        assertEquals("chat-list-scan", V4PlusMenuAction.Scan.testTag)
    }

    // ---------- v3 入口迁移 ----------

    @Test
    fun everyV3Entry_hasAPlaceInTheNewShell() {
        V3Entry.entries.forEach { entry ->
            val placements = v4EntryPlacements(entry)
            assertTrue("$entry 没有归属", placements.isNotEmpty())
            placements.forEach { placement ->
                // “+”菜单只在聊天页，且必须指明菜单项；其它位置不带菜单项。
                if (placement.slot == V4EntrySlot.PlusMenu) {
                    assertEquals("$entry", V4ShellTab.Chats, placement.tab)
                    assertNotNull("$entry", placement.plusAction)
                } else {
                    assertNull("$entry", placement.plusAction)
                }
            }
        }
    }

    @Test
    fun discoverEntries_allMoveToThePlusMenu() {
        val discover = V3Entry.entries.filter { it.origin == V3EntryOrigin.DiscoverTab }
        // v3 “发现”页只有扫一扫一个入口（DiscoverScreen 只有 onOpenScan）。
        assertEquals(listOf(V3Entry.DiscoverScan), discover)
        discover.forEach { entry ->
            val placements = v4EntryPlacements(entry)
            assertTrue(placements.any { it.slot == V4EntrySlot.PlusMenu && it.plusAction == V4PlusMenuAction.Scan })
        }
        // 每个“+”菜单项都至少承接一个 v3 入口，或是原型新增的“新建聊天”。
        val used = V3Entry.entries.flatMap(::v4EntryPlacements).mapNotNull { it.plusAction }.toSet()
        assertEquals(V4PlusMenuAction.entries.toSet() - V4PlusMenuAction.NewChat, used)
    }

    @Test
    fun mineAndMenuEntries_landWhereTheTaskRequires() {
        // 我的二维码 → “我的”页（顶栏左侧）。
        assertEquals(listOf(V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.TopBarStart)), v4EntryPlacements(V3Entry.MineMyQrCode))
        // “我的 → 设置”拆成独立的设置 Tab。
        assertEquals(listOf(V4EntryPlacement(V4ShellTab.Settings, V4EntrySlot.Tab)), v4EntryPlacements(V3Entry.MineSettings))
        // “我的”页其余条目留在“我的”页。
        listOf(V3Entry.MineProfile, V3Entry.MineFavorites, V3Entry.MineAccountSecurity, V3Entry.MineUserAgreement, V3Entry.MinePrivacyPolicy)
            .forEach { entry -> assertTrue("$entry", v4EntryPlacements(entry).any { it.tab == V4ShellTab.Mine }) }
        // 会话页 / 联系人页“☰”菜单：添加好友、创建群聊、扫一扫都进“+”菜单。
        mapOf(
            V3Entry.ChatListAddFriend to V4PlusMenuAction.AddFriend,
            V3Entry.ContactsAddFriend to V4PlusMenuAction.AddFriend,
            V3Entry.ChatListCreateGroup to V4PlusMenuAction.NewGroup,
            V3Entry.ContactsCreateGroup to V4PlusMenuAction.NewGroup,
            V3Entry.ChatListScan to V4PlusMenuAction.Scan,
        ).forEach { (entry, action) ->
            assertTrue("$entry", v4EntryPlacements(entry).any { it.plusAction == action })
        }
        // 联系人页顶栏（原型）：左扫一扫、右添加好友。
        assertTrue(v4EntryPlacements(V3Entry.DiscoverScan).contains(V4EntryPlacement(V4ShellTab.Contacts, V4EntrySlot.TopBarStart)))
        assertTrue(v4EntryPlacements(V3Entry.ContactsAddFriend).contains(V4EntryPlacement(V4ShellTab.Contacts, V4EntrySlot.TopBarEnd)))
        assertEquals(listOf(V4EntryPlacement(V4ShellTab.Chats, V4EntrySlot.PageRow)), v4EntryPlacements(V3Entry.ChatListSearch))
    }

    @Test
    fun discoverTab_isGoneFromSourcesAndResources() {
        val module = listOf(File("src/main"), File("app/src/main")).first { it.isDirectory }
        assertFalse(File(module, "java/com/redcode/im/androidapp/feature/discover/DiscoverScreen.kt").exists())
        // 扫码页本身仍在（入口迁到“+”菜单）。
        assertTrue(File(module, "java/com/redcode/im/androidapp/feature/discover/ScanScreen.kt").isFile)
        val shell = File(module, "java/com/redcode/im/androidapp/RedCodeApp.kt").readText()
        assertFalse(shell.contains("DiscoverScreen("))
        assertFalse(shell.contains("MainTab.Discover"))
        // 外壳把每个“+”菜单项都接到了现有功能上。
        V4PlusMenuAction.entries.forEach { action ->
            assertTrue("$action 未接入", shell.contains("V4PlusMenuAction.${action.name} ->"))
        }
        locales.forEach { dir -> assertFalse("$dir 仍有发现 Tab 文案", readStrings(dir).containsKey("nav_discover")) }
    }

    // ---------- 文案 ----------

    private val resourceRoot = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
    private val locales = listOf("values", "values-es", "values-fr", "values-de", "values-ja", "values-ru", "values-hi", "values-zh-rCN", "values-zh-rTW")
    private val han = Regex("[\\u4E00-\\u9FFF]")

    private fun readStrings(dir: String): Map<String, String> {
        val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder()
            .parse(File(resourceRoot, "$dir/strings.xml")).getElementsByTagName("string")
        return (0 until nodes.length).associate {
            val n = nodes.item(it)
            n.attributes.getNamedItem("name").nodeValue to n.textContent
        }
    }

    /** 由资源 id 反查名称（R.string 的静态字段）。 */
    private fun stringName(id: Int): String =
        R.string::class.java.fields.first { it.getInt(null) == id }.name

    @Test
    fun shellLabels_existInEveryLocale_andNormalEditionHasNoChinese() {
        val keys = (
            V4ShellTab.entries.map { it.labelRes } +
                V4PlusMenuAction.entries.map { it.labelRes } +
                listOf(R.string.v4_nav_new, R.string.edit, R.string.show_my_qr_code, R.string.v4_appearance)
            ).map(::stringName).toSet()
        assertTrue(keys.containsAll(listOf("nav_chats", "nav_contacts", "settings", "nav_me", "v4_nav_new_chat", "v4_nav_new_group", "add_friend", "scan")))
        locales.forEach { dir ->
            val values = readStrings(dir)
            keys.forEach { key ->
                assertFalse("$dir 缺少 $key", values[key].isNullOrBlank())
                // 非中文语言不出现中文；中文（简/繁）与日语本身使用汉字，不按此规则检查。
                if (dir != "values-zh-rCN" && dir != "values-zh-rTW" && dir != "values-ja") {
                    assertFalse("$dir/$key 含中文：${values[key]}", han.containsMatchIn(values.getValue(key)))
                }
            }
        }
        // 四个 Tab 名称在每种语言里互不相同。
        locales.forEach { dir ->
            val values = readStrings(dir)
            assertEquals(dir, 4, V4ShellTab.entries.map { values.getValue(stringName(it.labelRes)) }.toSet().size)
        }
    }

    // ---------- 系统栏图标 ----------

    @Test
    fun systemBarIcons_followV4ThemeWhereTheShellDrawsTheSurface() {
        // v3 整页始终浅色底：无论 v4 主题深浅都用深色图标。
        listOf(false, true).forEach { dark ->
            assertEquals(V4SystemBarIcons(false, false), v4ShellSystemBarIcons(dark, V4ShellSurface.LegacyPage))
        }
        // Tab 根页：状态栏压在 v4 顶栏上，随主题；正文仍是 v3 页面时导航栏保持深色图标。
        assertEquals(V4SystemBarIcons(false, false), v4ShellSystemBarIcons(dark = false, surface = V4ShellSurface.TabRoot))
        assertEquals(V4SystemBarIcons(true, false), v4ShellSystemBarIcons(dark = true, surface = V4ShellSurface.TabRoot))
        // 正文迁到 v4 后导航栏也随主题。
        assertEquals(
            V4SystemBarIcons(true, true),
            v4ShellSystemBarIcons(dark = true, surface = V4ShellSurface.TabRoot, tabBodyFollowsTheme = true),
        )
        assertEquals(
            V4SystemBarIcons(false, false),
            v4ShellSystemBarIcons(dark = false, surface = V4ShellSurface.TabRoot, tabBodyFollowsTheme = true),
        )
        // v4 整页：两处都随主题。
        assertEquals(V4SystemBarIcons(true, true), v4ShellSystemBarIcons(dark = true, surface = V4ShellSurface.V4Page))
        assertEquals(V4SystemBarIcons(false, false), v4ShellSystemBarIcons(dark = false, surface = V4ShellSurface.V4Page))
    }

    // ---------- 外观偏好作用到壳 ----------

    @Test
    fun shellAppearance_usesDefaultsUntilPreferencesLoad() {
        val light = v4ShellAppearance(persisted = null, systemDark = false)
        assertEquals(V4Appearance.Default, light.appearance)
        assertFalse(light.dark)
        assertEquals(V4Tokens.Light.bg, light.colors.bg)
        assertEquals(V4Accents.accent(V4Accents.DEFAULT_ID).light.accent, light.colors.accent)
        // 011 T031 起默认跟随系统：偏好未读出或没设置过时，系统深色即深色。
        val unset = v4ShellAppearance(persisted = null, systemDark = true)
        assertTrue(unset.dark)
        assertEquals(V4Tokens.Dark.bg, unset.colors.bg)
        // 用户手动选深色仍生效。
        val dark = v4ShellAppearance(persisted = V4Appearance(themeMode = V4ThemeMode.Dark), systemDark = false)
        assertTrue(dark.dark)
        assertEquals(V4Tokens.Dark.bg, dark.colors.bg)
    }

    @Test
    fun shellAppearance_themeModeOverridesSystem() {
        assertTrue(v4ShellAppearance(V4Appearance(themeMode = V4ThemeMode.Dark), systemDark = false).dark)
        assertFalse(v4ShellAppearance(V4Appearance(themeMode = V4ThemeMode.Light), systemDark = true).dark)
        assertTrue(v4ShellAppearance(V4Appearance(themeMode = V4ThemeMode.System), systemDark = true).dark)
    }

    @Test
    fun shellAppearance_accentAndFontScaleReachTheShellTheme() {
        V4Accents.ids.forEach { id ->
            listOf(false, true).forEach { systemDark ->
                val shell = v4ShellAppearance(V4Appearance(themeMode = V4ThemeMode.System, accentId = id), systemDark)
                val token = V4Accents.accent(id)
                val expected = if (systemDark) token.dark else token.light
                assertEquals("$id/$systemDark", expected.accent, shell.colors.accent)
                assertEquals("$id/$systemDark", expected.accentSoft, shell.colors.accentSoft)
                assertEquals(id, shell.colors.accentId)
            }
        }
        // 非法主色回落到默认主色，不让壳用到不存在的令牌。
        val fallback = v4ShellAppearance(V4Appearance(accentId = "no-such-accent"), systemDark = false)
        assertEquals(V4Accents.DEFAULT_ID, fallback.appearance.accentId)
        assertEquals(V4Accents.DEFAULT_ID, fallback.colors.accentId)
        // 字号档位原样带到壳，聊天正文字号随档位。
        V4FontScale.entries.forEach { scale ->
            val shell = v4ShellAppearance(V4Appearance(fontScale = scale), systemDark = false)
            assertEquals(scale, shell.appearance.fontScale)
            assertEquals(scale.messageSp.toFloat(), v4Typography(shell.appearance.fontScale).message.fontSize.value, 0f)
        }
    }

    @Test
    fun appearanceStoreChanges_flowIntoShellThemeAndSystemBars() = runBlocking {
        val store = InMemoryV4AppearanceStore()
        var shell = v4ShellAppearance(store.v4Appearance.first(), systemDark = false)
        assertFalse(shell.dark)
        assertEquals(V4SystemBarIcons(false, false), v4ShellSystemBarIcons(shell.dark, V4ShellSurface.TabRoot))

        store.setV4ThemeMode(V4ThemeMode.Dark)
        store.setV4Accent("violet")
        store.setV4FontScale(V4FontScale.Large)
        shell = v4ShellAppearance(store.v4Appearance.first(), systemDark = false)
        assertTrue(shell.dark)
        assertEquals(V4Accents.accent("violet").dark.accent, shell.colors.accent)
        assertEquals(V4Tokens.Dark.bg, shell.colors.bg)
        assertEquals(V4FontScale.Large, shell.appearance.fontScale)
        // 深色主题：Tab 根页状态栏用浅色图标，v4 整页上下都用浅色图标。
        assertEquals(V4SystemBarIcons(true, false), v4ShellSystemBarIcons(shell.dark, V4ShellSurface.TabRoot))
        assertEquals(V4SystemBarIcons(true, true), v4ShellSystemBarIcons(shell.dark, V4ShellSurface.V4Page))

        store.setV4ThemeMode(V4ThemeMode.Light)
        shell = v4ShellAppearance(store.v4Appearance.first(), systemDark = true)
        assertFalse(shell.dark)
        assertEquals(V4Accents.accent("violet").light.accent, shell.colors.accent)
    }
}
