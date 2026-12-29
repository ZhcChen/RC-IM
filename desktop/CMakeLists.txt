# Chatly v4 桌面端（CUI 跨平台）。规格见 specs/022-desktop-cui。
cmake_minimum_required(VERSION 3.24) # FetchContent 的 DOWNLOAD_EXTRACT_TIMESTAMP 需要 3.24
project(chatly_desktop C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(APPLE)
    enable_language(OBJC)
endif()

include(FetchContent)
# CUI 固定到 v1.5.0 的提交（源码包按 SHA-256 校验）；升级时同步 DEPENDENCIES.md。
# 网络不稳时可先下载同一源码包，再用 -DCHATLY_CUI_URL=file:///绝对路径/xxx.tar.gz 指向本地文件（校验不变）；
# 或用 CMake 自带的 -DFETCHCONTENT_SOURCE_DIR_CUI=<已解压目录>。
set(CHATLY_CUI_URL "https://codeload.github.com/yappologistic/CUI/tar.gz/f9597a30d3bba4f7ef3e0f918e31c28bdcd4d2a3"
    CACHE STRING "CUI v1.5.0 源码包地址")
# 本地补丁（patches/，说明见 DEPENDENCIES.md）：cui-text-input-api（自绘编辑器的输入法接口，T091）与
# cui-password-no-undo（密码框不留撤销快照、撤销快照释放前清零，T020/T021 复核 M5）各平台都打；
# macos 补丁只改 macOS 后端，按顺序叠加。cmake/apply_patches.cmake 整串处理（先退回原始源码再全部重打，见脚本说明），
# 全新目录、已打全的旧目录、只打过旧补丁子集的旧目录重新配置都能得到同样的结果。
set(CHATLY_CUI_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-text-input-api.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-password-no-undo.patch"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-perf-telemetry.patch")
if(APPLE)
    list(APPEND CHATLY_CUI_PATCHES
        "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-macos-ime-key-order.patch"
        "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-macos-ime-preedit.patch"
        "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-macos-start-accessory.patch"
        "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-macos-ime-preedit-surrogate.patch")
endif()
if(WIN32)
    list(APPEND CHATLY_CUI_PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/patches/cui-windows-font-vcenter.patch")
endif()
string(REPLACE ";" "|" CHATLY_CUI_PATCHES_ARG "${CHATLY_CUI_PATCHES}")
# 补丁与脚本内容的摘要也放进 PATCH_COMMAND：只改补丁内容（文件名不变）时 FetchContent 同样会重跑补丁步骤；
# 脚本从 _deps/cui-src/.chatly-cui-orig/ 或下载包取原件重打，已打过的补丁内容改了也能重打成功
set(CHATLY_CUI_PATCH_SIG "")
foreach(p IN LISTS CHATLY_CUI_PATCHES ITEMS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patches.cmake")
    file(SHA256 "${p}" h)
    string(APPEND CHATLY_CUI_PATCH_SIG "${h}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${p}")   # 改了补丁，下次构建自动重新配置
endforeach()
string(SHA256 CHATLY_CUI_PATCH_SIG "${CHATLY_CUI_PATCH_SIG}")
set(CHATLY_CUI_PATCH PATCH_COMMAND ${CMAKE_COMMAND} "-DCHATLY_PATCHES=${CHATLY_CUI_PATCHES_ARG}"
    "-DCHATLY_PATCH_SIG=${CHATLY_CUI_PATCH_SIG}"
    "-DCHATLY_CUI_ARCHIVE=${FETCHCONTENT_BASE_DIR}/cui-subbuild/cui-populate-prefix/src/archive.tar" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patches.cmake")
FetchContent_Declare(cui
    URL "${CHATLY_CUI_URL}"
    URL_HASH SHA256=c03f673f9ab6e01ad8f8a7c5e0877775a96c514beb95653934ddf1a2502cc221
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    ${CHATLY_CUI_PATCH})
FetchContent_MakeAvailable(cui)

set(CHATLY_WARNINGS)
if(MSVC)
    set(CHATLY_WARNINGS /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS)
else()
    set(CHATLY_WARNINGS -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

# 业务核心（纯 C，022 P1）
add_subdirectory(core)

# 界面层（窗口版与无头截图共用）：组合根 app.c，核心桥接 bridge*.c，假核心 fake/（夹具驱动），
# theme/ 设计令牌与字体，ui/ 绘制件与组件（T090 起扩展），pages/ 页面（022 T087）
# 平台最小层（022 T093，src/platform/platform.h）：公共纯逻辑 + 公共窗口流程 + 各平台实现，只链接系统库。
# 系统集成（022 T051，src/platform/platform_shell.h）：公共纯逻辑 platform_shell_common.c、单实例流程 platform_shell.c、各平台绑定。
set(CHATLY_PLATFORM_SRC src/platform/platform_common.c src/platform/platform_window.c
    src/platform/platform_shell_common.c src/platform/platform_shell.c src/platform/platform_tray_common.c)
if(APPLE)
    list(APPEND CHATLY_PLATFORM_SRC src/platform/platform_macos.m src/platform/platform_shell_macos.m)
    set_source_files_properties(src/platform/platform_macos.m src/platform/platform_shell_macos.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(WIN32)
    list(APPEND CHATLY_PLATFORM_SRC src/platform/platform_win32.c src/platform/platform_shell_win32.c
        src/platform/platform_toast_win32.c src/platform/platform_tray_win32.c)
else()
    list(APPEND CHATLY_PLATFORM_SRC src/platform/platform_linux.c src/platform/platform_shell_linux.c)
endif()
set(CHATLY_BRIDGE_SRC src/bridge.c src/bridge_chat.c src/bridge_forward.c src/bridge_attach.c src/bridge_extras.c src/bridge_mention.c src/unicode_mention.c src/unicode_mention_data.c
    src/bridge_profile.c src/bridge_friends.c src/bridge_groups.c src/bridge_tools.c src/bridge_emoji.c src/bridge_stkpack.c src/bridge_storage.c src/bridge_asr.c src/bridge_settings.c src/bridge_folders.c src/bridge_usersettings.c src/bridge_account.c src/bridge_subscription.c src/fake/fake_subscription.c src/fake/fake_core.c src/fake/fake_chat.c src/fake/fake_attach.c src/fake/fake_extras.c src/fake/fake_stkpack.c src/fake/fake_storage.c
    src/fake/fake_profile.c src/fake/fake_friends.c src/fake/fake_groups.c src/fake/fake_folders.c src/fake/fake_tools.c src/fake/fake_usersettings.c src/fake/fake_account.c src/fake/jsonl.c)
# 路由与登录状态机、外壳列宽（纯 C，ui_tests 也链接）与假服务（022 T020/T021）
set(CHATLY_ROUTER_SRC src/router.c src/shell_layout.c src/backend_core.c src/fake/fake_backend.c)
# 平台图片解码（022 T092，D32：照片一律走系统解码器）：macOS ImageIO，Windows WIC，Linux 桩
# 平台音视频（022 T095，D30：系统框架，不打包 FFmpeg）：macOS AVFoundation，Windows Media Foundation（按需加载），Linux 桩；
# 与图片解码同组（ui_tests 也链接）
set(CHATLY_IMAGE_SRC src/platform/image_common.c src/platform/media_common.c)
if(APPLE)
    list(APPEND CHATLY_IMAGE_SRC src/platform/image_macos.m src/platform/media_macos.m)
    set_source_files_properties(src/platform/image_macos.m src/platform/media_macos.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set(CHATLY_IMAGE_LIBS "-framework Foundation" "-framework ImageIO" "-framework CoreGraphics" "-framework AVFoundation"
        "-framework CoreMedia" "-framework CoreVideo" "-framework AudioToolbox")
elseif(WIN32)
    list(APPEND CHATLY_IMAGE_SRC src/platform/image_win32.c src/platform/media_win32.c)
    set(CHATLY_IMAGE_LIBS windowscodecs ole32 oleaut32)
else()
    list(APPEND CHATLY_IMAGE_SRC src/platform/image_linux.c src/platform/media_linux.c)
    set(CHATLY_IMAGE_LIBS)
endif()
add_library(chatly_app STATIC src/app.c src/perf.c src/bridge_core.c ${CHATLY_BRIDGE_SRC} ${CHATLY_ROUTER_SRC} src/paths.c src/syslocale.c
    src/theme/fonts.c src/theme/palette.c src/theme/typography.c
    src/ui/text.c src/ui/icon.c src/ui/widgets.c src/ui/assets.c src/ui/emoji_anim.c src/ui/emoji_anim_logic.c
    src/ui/overlay_logic.c src/ui/overlay.c src/ui/mediaplay.c src/ui/controls.c src/ui/vlist.c src/ui/avatar.c src/ui/comp_logic.c
    src/ui/editor.c src/ui/editor_view.c src/ui/selectable.c
    src/ui/qr_png.c src/ui/idlist.c src/ui/imglru.c src/ui/imgcache.c src/ui/lthumb.c src/ui/viewer_logic.c src/ui/open_policy.c src/fake/fake_images.c ${CHATLY_IMAGE_SRC}
    src/pages/shell.c src/pages/rail.c src/pages/chat_list.c src/pages/chat.c src/pages/chat_composer.c src/pages/chat_menu.c
    src/pages/chat_attach.c src/pages/chat_forward.c src/pages/chat_modals.c src/pages/chat_viewer.c src/pages/chat_emoji.c src/pages/chat_stickers.c src/pages/chat_media.c src/pages/chat_tools.c src/pages/search_global.c src/pages/chat_poll.c src/pages/message.c src/pages/info_panel.c
    src/pages/auth.c src/pages/system.c src/pages/friends.c src/pages/groups.c src/pages/folders.c src/pages/qr.c src/pages/settings.c src/pages/settings_pages.c src/pages/settings_server.c src/pages/settings_account.c src/pages/settings_storage.c src/pages/settings_subscription.c
    ${CHATLY_PLATFORM_SRC})
target_include_directories(chatly_app PUBLIC src)
target_link_libraries(chatly_app PUBLIC cui::cui chatly_core ${CHATLY_IMAGE_LIBS})
target_compile_options(chatly_app PRIVATE $<$<COMPILE_LANGUAGE:C>:${CHATLY_WARNINGS}>)
if(APPLE)
    target_link_libraries(chatly_app PUBLIC "-framework Cocoa" "-framework UniformTypeIdentifiers"
        "-framework UserNotifications" "-framework Network")
elseif(WIN32)
    target_link_libraries(chatly_app PUBLIC user32 gdi32 shell32 comdlg32 advapi32 ole32)   # dwmapi、shcore、combase 运行时按需加载
endif()

# 素材复制到可执行文件旁的 assets/，运行时按可执行文件位置查找（可用环境变量 CHATLY_ASSETS 覆盖）；
# 假核心夹具复制到 fixtures/（可用 CHATLY_FIXTURE 指定文件）。
set(CHATLY_ASSETS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/assets")
set(CHATLY_FIXTURES_SRC "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui")
function(chatly_copy_assets target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CHATLY_ASSETS_SRC}" "$<TARGET_FILE_DIR:${target}>/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CHATLY_FIXTURES_SRC}" "$<TARGET_FILE_DIR:${target}>/fixtures")
endfunction()

# 窗口程序
# 版本号（022 T061）：打包脚本 desktop/packaging/macos/package.sh 用同一组值写 Info.plist；`chatly --version` 无窗口打印。
set(CHATLY_APP_VERSION "4.0.0" CACHE STRING "应用版本（CFBundleShortVersionString / X-Client-Version）")
set(CHATLY_BUILD_NUMBER "403" CACHE STRING "构建号（CFBundleVersion / X-Client-Build）")
if(NOT CHATLY_APP_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$" OR NOT CHATLY_BUILD_NUMBER MATCHES "^[0-9]+$")
    message(FATAL_ERROR "CHATLY_APP_VERSION 须为 x.y.z、CHATLY_BUILD_NUMBER 须为整数（当前：${CHATLY_APP_VERSION} / ${CHATLY_BUILD_NUMBER}）")
endif()
add_executable(chatly src/main.c)
target_link_libraries(chatly PRIVATE chatly_app)
target_compile_definitions(chatly PRIVATE CHATLY_APP_VERSION="${CHATLY_APP_VERSION}" CHATLY_BUILD_NUMBER=${CHATLY_BUILD_NUMBER})
target_compile_options(chatly PRIVATE ${CHATLY_WARNINGS})
# zig 交叉编译（MinGW ABI）不接受 cui_app_target 在 Release 下加的 -flto=auto，这里按同样意图自行设置。
if(WIN32 AND CMAKE_C_COMPILER MATCHES "zig")
    set_target_properties(chatly PROPERTIES WIN32_EXECUTABLE ON)
    # 图标（1 号）与版本信息资源（022 T062）：zig rc 编译，显示名按编译版本（与 src/edition.c、packaging/windows 同一张表）
    enable_language(RC)
    string(REPLACE "." ";" _chatly_ver "${CHATLY_APP_VERSION}")
    list(GET _chatly_ver 0 CHATLY_RC_VER_MAJOR)
    list(GET _chatly_ver 1 CHATLY_RC_VER_MINOR)
    list(GET _chatly_ver 2 CHATLY_RC_VER_PATCH)
    if(RC_EDITION STREQUAL "zh")
        set(CHATLY_RC_DISPLAY_NAME "Chatly 中文特供版")
    elseif(RC_EDITION STREQUAL "es")
        set(CHATLY_RC_DISPLAY_NAME "Chatly ES")
    else()
        set(CHATLY_RC_DISPLAY_NAME "Chatly")
    endif()
    set(CHATLY_RC_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/app_icon.ico")
    configure_file(packaging/windows/chatly.rc.in "${CMAKE_CURRENT_BINARY_DIR}/chatly.rc" @ONLY)
    target_sources(chatly PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/chatly.rc")
    target_link_options(chatly PRIVATE -Wl,--subsystem,windows $<$<CONFIG:Release,MinSizeRel>:-Wl,--gc-sections>)
else()
    cui_app_target(chatly)
endif()
chatly_copy_assets(chatly)

# 无头截图 / 交互验证（软件渲染，不开窗口）
add_executable(cui_shot shot/shot.c shot/scenes_ui.c shot/scenes_auth.c shot/scenes_friends.c shot/scenes_groups.c shot/scenes_tools.c shot/scenes_settings.c shot/scenes_usersettings.c shot/scenes_account.c)
target_link_libraries(cui_shot PRIVATE chatly_app)
target_compile_options(cui_shot PRIVATE ${CHATLY_WARNINGS})
chatly_copy_assets(cui_shot)
# chatly 与 cui_shot 在 Windows 上输出到同一目录，两个 POST_BUILD 并行 copy_directory 会偶发失败（2026-12-06 实测），串行化
add_dependencies(cui_shot chatly)

# 平台行为探针（会短暂打开窗口，不进 desktop.test 默认集合；默认无干扰模式，见 T009）
add_executable(wake_probe tests/wake_probe.c)
target_link_libraries(wake_probe PRIVATE chatly_app)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(wake_probe PRIVATE Threads::Threads)
endif()
# 平台最小层探针（022 T093）：`platform_probe nowindow` 不开窗口（本机可跑）；`platform_probe window` 在无干扰模式下开窗口
add_executable(platform_probe tests/platform_probe.c)
target_link_libraries(platform_probe PRIVATE chatly_app)
target_compile_options(platform_probe PRIVATE ${CHATLY_WARNINGS})
if(NOT WIN32)
    target_link_libraries(platform_probe PRIVATE Threads::Threads)
endif()
if(APPLE)
    add_executable(ime_key_order_probe tests/ime_key_order_macos.m)
    target_link_libraries(ime_key_order_probe PRIVATE cui::cui "-framework Cocoa")
    target_compile_options(ime_key_order_probe PRIVATE -fobjc-arc)
    add_executable(start_accessory_probe tests/start_accessory_macos.m)
    target_link_libraries(start_accessory_probe PRIVATE cui::cui "-framework Cocoa")
    target_compile_options(start_accessory_probe PRIVATE -fobjc-arc)
    # 系统集成探针（022 T051）：`platform_shell_probe nowindow <临时目录>` 不开窗口、Accessory 进程，本机可跑
    add_executable(platform_shell_probe tests/platform_shell_probe_macos.m)
    target_link_libraries(platform_shell_probe PRIVATE chatly_app)
    target_compile_options(platform_shell_probe PRIVATE -fobjc-arc)
elseif(WIN32)
    # 系统集成探针（022 T051）：`platform_shell_probe nowindow` 不开窗口；`window` 在无干扰模式下开窗口（只在 Windows CI 跑）
    add_executable(platform_shell_probe tests/platform_shell_probe_win32.c)
    target_link_libraries(platform_shell_probe PRIVATE chatly_app)
    target_compile_options(platform_shell_probe PRIVATE ${CHATLY_WARNINGS})
endif()

# 设计资源与多语言生成产物（022 T088/T089，生成器在 tools/，产物入库）
target_sources(chatly_app PRIVATE src/theme/v4_tokens.c src/theme/v4_icons.c src/theme/v4_emoji.c)

# 界面层纯 C 单测（不依赖 CUI、不开窗口）：设计资源表、多语言底座、bridge 代号重取与快照转换、假核心。
# make desktop.test 会运行。链接核心静态库只为用公开的快照构造与释放接口（假核心用）。
add_executable(ui_tests tests/ui_tests.c tests/ui_bridge_tests.c tests/ui_friends_tests.c tests/ui_groups_tests.c tests/ui_tools_tests.c tests/ui_settings_tests.c tests/ui_lowfix_tests.c tests/ui_platform_tests.c tests/ui_comp_tests.c tests/ui_editor_tests.c
    tests/ui_image_tests.c tests/ui_router_tests.c tests/ui_media_tests.c tests/ui_media_av_tests.c tests/ui_emoji_anim_tests.c src/ui/emoji_anim_logic.c src/ui/viewer_logic.c src/ui/open_policy.c src/ui/lthumb.c src/ui/imglru.c src/ui/qr_png.c src/ui/idlist.c ${CHATLY_IMAGE_SRC} ${CHATLY_ROUTER_SRC}
    src/platform/platform_common.c src/platform/platform_shell_common.c src/platform/platform_tray_common.c tests/ui_platform_shell_tests.c src/ui/overlay_logic.c src/ui/vlist.c src/ui/comp_logic.c src/ui/editor.c
    src/theme/v4_tokens.c src/theme/v4_icons.c src/theme/v4_emoji.c
    ${CHATLY_BRIDGE_SRC} src/paths.c)
target_include_directories(ui_tests PRIVATE src)
# 随包资源一致性用例（T096 帧图集）读源码树里的 assets；交叉编译到 Windows 运行时找不到会跳过
target_compile_definitions(ui_tests PRIVATE CHATLY_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
# strdup 内存不足注入点（src/test_alloc.h）：只有 ui_tests 编译时启用
target_compile_definitions(ui_tests PRIVATE CHATLY_TEST_ALLOC=1)
target_link_libraries(ui_tests PRIVATE chatly_core ${CHATLY_IMAGE_LIBS})
if(NOT WIN32)
    target_link_libraries(ui_tests PRIVATE Threads::Threads)   # ui_platform_shell_tests 的跨线程投递
endif()
target_compile_options(ui_tests PRIVATE ${CHATLY_WARNINGS})
add_custom_command(TARGET ui_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CHATLY_FIXTURES_SRC}" "$<TARGET_FILE_DIR:ui_tests>/fixtures")
add_dependencies(ui_tests cui_shot) # 与 chatly / cui_shot 的 POST_BUILD 复制同一目录，串行化（Windows 并行复制偶发失败）
# 多语言：运行时 i18n.c + 生成的字符串表（tools/gen_i18n.mjs），界面用 #include "i18n/i18n.h"
target_sources(chatly_app PRIVATE src/i18n/i18n.c src/i18n/i18n_data.c)
target_sources(ui_tests PRIVATE src/i18n/i18n.c src/i18n/i18n_data.c)
# 三种编译版本（022 T060）：RC_EDITION=normal|zh|es（缓存变量在 core/CMakeLists.txt 定义并校验；make 目标用 EDITION= 传入）。
# 显示名、AUMID 后缀、产物尾缀在 src/edition.c（窗口标题、Toast 发送者名、--version）；打包脚本按同一张表命名。
message(STATUS "Chatly 编译版本 RC_EDITION=${RC_EDITION}")
target_sources(chatly_app PRIVATE src/edition.c src/notify_rules.c src/desktop_shell.c)   # 系统集成接入（T051b）
target_sources(ui_tests PRIVATE src/edition.c src/notify_rules.c tests/ui_shell_app_tests.c)
if(APPLE)   # macOS 应用菜单与菜单栏图标（T051b）
    target_sources(chatly_app PRIVATE src/platform/platform_menu_macos.m)
    set_source_files_properties(src/platform/platform_menu_macos.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
