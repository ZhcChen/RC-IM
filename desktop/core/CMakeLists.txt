# chatly_core：纯 C 业务核心（022 P1）。设计见 README.md，依赖版本与校验见 ../DEPENDENCIES.md。
# 零第三方依赖（用户 2026-12-06）：核心只用 C 标准库与系统 API，不编译任何第三方源码。

# ---- 核心静态库 ----
# 网络层用系统网络栈（零依赖，022 T098）：macOS NSURLSession，Windows WinHTTP，其他平台空实现
if(APPLE)
    set(CHATLY_NET_SRC src/net_apple.m)
    set_source_files_properties(src/net_apple.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
elseif(WIN32)
    set(CHATLY_NET_SRC src/net_win.c)
else()
    set(CHATLY_NET_SRC src/net_stub.c)
endif()
add_library(chatly_core STATIC src/core.c src/thread.c src/crypto.c src/utf8.c src/json.c src/netq.c src/netcancel.c src/api.c src/qr.c src/transfer.c
    src/auth.c ${CHATLY_NET_SRC}
    src/arena.c src/model.c src/fileio.c src/kvlog.c src/store.c src/zipw.c src/log.c src/prefs.c
    src/db.c
    src/ws_session.c src/typing.c src/mention.c)
target_include_directories(chatly_core PUBLIC include PRIVATE src)
target_compile_options(chatly_core PRIVATE $<$<COMPILE_LANGUAGE:C,OBJC>:${CHATLY_WARNINGS}>)
if(APPLE)
    target_link_libraries(chatly_core PUBLIC "-framework Foundation" "-framework CFNetwork")
endif()
if(WIN32)
    target_link_libraries(chatly_core PUBLIC winhttp bcrypt)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(chatly_core PUBLIC Threads::Threads)
endif()

# ---- 测试与探针（命令行程序，不开窗口） ----
add_executable(core_tests tests/test_main.c tests/test_codec.c tests/test_net.c tests/test_deps.c tests/test_model.c tests/test_json.c
    tests/test_store.c tests/test_log.c tests/test_prefs.c tests/test_api.c tests/test_qr.c tests/test_transfer.c tests/test_auth.c tests/testsrv.c tests/wsframe.c
    tests/test_db.c
    tests/test_ws_session.c tests/wssrv.c tests/test_typing.c tests/test_mention.c)
target_include_directories(core_tests PRIVATE src)
target_link_libraries(core_tests PRIVATE chatly_core)
target_compile_options(core_tests PRIVATE ${CHATLY_WARNINGS})
if(WIN32)
    target_link_libraries(core_tests PRIVATE ws2_32) # 环回假服务端用原始套接字
endif()
add_custom_command(TARGET core_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:core_tests>/test-fixtures"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/contract/ws_server_events.json"
            "$<TARGET_FILE_DIR:core_tests>/test-fixtures/ws_server_events.json"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/contract/api_contract"
            "$<TARGET_FILE_DIR:core_tests>/test-fixtures/api_contract")

add_executable(core_net_probe tools/net_probe.c)
target_include_directories(core_net_probe PRIVATE src)
target_link_libraries(core_net_probe PRIVATE chatly_core)
target_compile_options(core_net_probe PRIVATE ${CHATLY_WARNINGS})
add_executable(core_auth_probe tools/auth_probe.c)
target_include_directories(core_auth_probe PRIVATE src)
target_link_libraries(core_auth_probe PRIVATE chatly_core)
target_compile_options(core_auth_probe PRIVATE ${CHATLY_WARNINGS})

# ---- 记住账号与记住密码（022 T075）：追加源文件、Windows ACL（advapi32）与 Swift 生成的夹具 ----
target_sources(chatly_core PRIVATE src/remember.c src/datadir.c)
if(WIN32)
    target_link_libraries(chatly_core PUBLIC advapi32)
endif()
target_sources(core_tests PRIVATE tests/test_remember.c)
add_custom_command(TARGET core_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:core_tests>/test-fixtures/remember"
    COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/remember/remembered_passwords.json"
            "$<TARGET_FILE_DIR:core_tests>/test-fixtures/remember/remembered_passwords.json")

add_executable(core_ws_probe tools/ws_probe.c)
target_include_directories(core_ws_probe PRIVATE src)
target_link_libraries(core_ws_probe PRIVATE chatly_core)
target_compile_options(core_ws_probe PRIVATE ${CHATLY_WARNINGS})
if(WIN32)
    target_link_libraries(core_ws_probe PRIVATE ws2_32) # 探针内的 TCP 中继
endif()

# ---- 视图快照（022 T079）：不可变、引用计数的会话列表与时间线窗口快照 ----
target_sources(chatly_core PRIVATE src/snapshot.c)
target_sources(core_tests PRIVATE tests/test_snapshot.c)
# ---- 编译版本与账号权益（022 T017）：RC_EDITION=normal|zh|es（打包入口另行强制显式指定）----
set(RC_EDITION "normal" CACHE STRING "编译版本：normal（正常版）| zh（中文特供版）| es（西语固定版）")
set_property(CACHE RC_EDITION PROPERTY STRINGS normal zh es)
if(NOT RC_EDITION MATCHES "^(normal|zh|es)$")
    message(FATAL_ERROR "RC_EDITION 只能是 normal、zh 或 es（当前：${RC_EDITION}）")
endif()
target_sources(chatly_core PRIVATE src/policy.c)
set_source_files_properties(src/policy.c PROPERTIES COMPILE_DEFINITIONS "CHATLY_EDITION=\"${RC_EDITION}\"")
target_sources(core_tests PRIVATE tests/test_policy.c)
# ---- 扫码登录（022 T074）：状态机、兑换与联调探针 ----
target_sources(chatly_core PRIVATE src/qr_login.c)
target_sources(core_tests PRIVATE tests/test_qr_login.c)
add_executable(core_qr_probe tools/qr_probe.c)
target_include_directories(core_qr_probe PRIVATE src)
target_link_libraries(core_qr_probe PRIVATE chatly_core)
target_compile_options(core_qr_probe PRIVATE ${CHATLY_WARNINGS})
# ---- 更新检查与下载（022 T018） ----
target_sources(chatly_core PRIVATE src/update.c)
target_sources(core_tests PRIVATE tests/test_update.c)
# ---- 会话列表同步（022 T080）：缓存先显、服务端同步、乐观操作、列表类实时事件 ----
target_sources(chatly_core PRIVATE src/chat_sync.c)
target_sources(core_tests PRIVATE tests/test_chat_sync.c)
add_executable(core_chats_probe tools/chats_probe.c) # 本机 API 联调探针（两个一次性账号）
target_include_directories(core_chats_probe PRIVATE src)
target_link_libraries(core_chats_probe PRIVATE chatly_core)
target_compile_options(core_chats_probe PRIVATE ${CHATLY_WARNINGS})
# ---- 时间线同步（022 T081）：窗口、分页、缺口检测与补拉 ----
target_sources(chatly_core PRIVATE src/timeline.c)
target_sources(core_tests PRIVATE tests/test_timeline.c)
add_executable(core_tl_probe tools/tl_probe.c)
target_include_directories(core_tl_probe PRIVATE src)
target_link_libraries(core_tl_probe PRIVATE chatly_core)
target_compile_options(core_tl_probe PRIVATE ${CHATLY_WARNINGS})
# ---- 图片管线（022 T092）：签名地址、按账号磁盘缓存、图片线程下载与解码（解码器由平台层注入） ----
target_sources(chatly_core PRIVATE src/img.c)
target_sources(core_tests PRIVATE tests/test_img.c)
# ---- 已读与未读（022 T083）：上报节流、水位、已读详情 ----
target_sources(chatly_core PRIVATE src/read_state.c)
target_sources(core_tests PRIVATE tests/test_read_state.c)
add_executable(core_read_probe tools/read_probe.c) # 本机 API 联调探针（两个一次性账号）
target_include_directories(core_read_probe PRIVATE src)
target_link_libraries(core_read_probe PRIVATE chatly_core)
target_compile_options(core_read_probe PRIVATE ${CHATLY_WARNINGS})
# ---- 发送管线（022 T082）：三态、幂等重试、重发与丢弃、回执与广播去重 ----
target_sources(chatly_core PRIVATE src/send.c)
target_sources(core_tests PRIVATE tests/test_send.c)
# ---- 兑换码与我的订阅（023 T006）：兑换命令、错误码映射、成功后重拉权益 ----
target_sources(chatly_core PRIVATE src/redeem.c)
target_sources(core_tests PRIVATE tests/test_redeem.c)

# T084 撤回、删除与对账
target_sources(chatly_core PRIVATE src/msg_delete.c src/profile.c src/msg_extras.c)
target_sources(core_tests PRIVATE tests/test_msg_delete.c tests/test_msg_edit.c tests/test_profile.c tests/test_msg_extras.c)
add_executable(core_md_probe tools/md_probe.c) # 本机 API 联调探针（022 T084，两个一次性账号）
target_include_directories(core_md_probe PRIVATE src)
target_link_libraries(core_md_probe PRIVATE chatly_core)
target_compile_options(core_md_probe PRIVATE ${CHATLY_WARNINGS})
if(WIN32)
    target_link_libraries(core_md_probe PRIVATE ws2_32) # 探针内的 TCP 中继
endif()
# T030 编辑消息与会话草稿（核心接口；编辑命令在 msg_delete.c，测试 tests/test_msg_edit.c）
add_executable(core_edit_probe tools/edit_probe.c) # 本机 API 联调探针（两个一次性账号、两个核心）
target_include_directories(core_edit_probe PRIVATE src)
target_link_libraries(core_edit_probe PRIVATE chatly_core)
target_compile_options(core_edit_probe PRIVATE ${CHATLY_WARNINGS})
# T025 / T030 用户资料、在线状态、群成员与共享媒体（核心接口在 profile.c，测试 tests/test_profile.c）
add_executable(core_profile_probe tools/profile_probe.c) # 本机 API 联调探针（三个一次性账号、三个核心）
target_include_directories(core_profile_probe PRIVATE src)
target_link_libraries(core_profile_probe PRIVATE chatly_core)
target_compile_options(core_profile_probe PRIVATE ${CHATLY_WARNINGS})
# T031 表情回应、置顶与置顶列表、收藏、@所有人（核心接口在 msg_extras.c，测试 tests/test_msg_extras.c）
add_executable(core_mx_probe tools/mx_probe.c) # 本机 API 联调探针（两个一次性账号、两个核心）
target_include_directories(core_mx_probe PRIVATE src)
target_link_libraries(core_mx_probe PRIVATE chatly_core)
target_compile_options(core_mx_probe PRIVATE ${CHATLY_WARNINGS})
# T032 附件上传与下载（核心接口在 attach.c；图片压缩用系统编解码：macOS ImageIO，Windows WIC，其他平台不压缩）
if(APPLE)
    target_sources(chatly_core PRIVATE src/imgcodec_apple.c)
    target_link_libraries(chatly_core PUBLIC "-framework ImageIO" "-framework CoreGraphics" "-framework CoreFoundation")
elseif(WIN32)
    target_sources(chatly_core PRIVATE src/imgcodec_win.c)
    target_link_libraries(chatly_core PUBLIC windowscodecs ole32 oleaut32 shell32 uuid)
else()
    target_sources(chatly_core PRIVATE src/imgcodec_stub.c)
endif()
target_sources(chatly_core PRIVATE src/imgcodec.c src/attach.c)
target_sources(core_tests PRIVATE tests/test_attach.c)
add_executable(core_attach_probe tools/attach_probe.c) # 本机 API 联调探针（两个一次性账号、两个核心）
target_include_directories(core_attach_probe PRIVATE src)
target_link_libraries(core_attach_probe PRIVATE chatly_core)
target_compile_options(core_attach_probe PRIVATE ${CHATLY_WARNINGS})
# 缺口：群设置（GroupPolicy）、缩略图、上传待发行恢复、语音与类型名单（核心接口在 profile.c / attach.c）
add_executable(core_gaps_probe tools/gaps_probe.c) # 本机 API 联调探针（两个一次性账号、两个核心）
target_include_directories(core_gaps_probe PRIVATE src)
target_link_libraries(core_gaps_probe PRIVATE chatly_core)
target_compile_options(core_gaps_probe PRIVATE ${CHATLY_WARNINGS})
# T040 好友、申请、黑名单、举报、我的二维码（核心接口在 friends.c，测试 tests/test_friends.c）
target_sources(chatly_core PRIVATE src/friends.c)
target_sources(core_tests PRIVATE tests/test_friends.c)
# T041 群管理（核心接口在 groups.c，测试 tests/test_groups.c）
target_sources(chatly_core PRIVATE src/groups.c)
target_sources(core_tests PRIVATE tests/test_groups.c)
# T034 贴纸包与发贴纸（核心接口在 stickers.c，发送走 attach.c / send.c，测试 tests/test_stickers.c）
target_sources(chatly_core PRIVATE src/stickers.c)
# T050 缓存统计与清理、自动下载（src/cachemgmt.c、src/autodl.c，测试 tests/test_cachemgmt.c）
target_sources(chatly_core PRIVATE src/cachemgmt.c)
target_sources(core_tests PRIVATE tests/test_cachemgmt.c)
target_sources(core_tests PRIVATE tests/test_stickers.c)
# T050 服务端保存的用户设置、隐私例外、隐私政策（核心接口在 usersettings.c，测试 tests/test_usersettings.c）
target_sources(chatly_core PRIVATE src/usersettings.c)
target_sources(core_tests PRIVATE tests/test_usersettings.c)
# T035 会话工具：投票、会话内搜索、翻译、链接预览解析、清空聊天记录（chat_tools.c，测试 tests/test_chat_tools.c）
target_sources(chatly_core PRIVATE src/chat_tools.c)
target_sources(core_tests PRIVATE tests/test_chat_tools.c)
# T050 账号页：资料与头像、改密码、设备、登录记录、删除账号、反馈（account.c，测试 tests/test_account.c）
target_sources(chatly_core PRIVATE src/account.c src/gunzip.c src/asr.c)
target_sources(core_tests PRIVATE tests/test_account.c tests/test_asr.c)

# TinyASR 端侧离线语音识别（2026-12-29 用户确认引入，GPL-3.0-or-later + Section 7；零第三方 Cargo 依赖）
if(APPLE)
    set(CHATLY_TINYASR_LIB "${CMAKE_CURRENT_SOURCE_DIR}/../../tinyasr-core/target/macos-universal-static/release/libtinyasr.a")
elseif(WIN32)
    set(CHATLY_TINYASR_LIB "${CMAKE_CURRENT_SOURCE_DIR}/../../tinyasr-core/target/x86_64-pc-windows-gnu/release/libtinyasr.a")
else()
    set(CHATLY_TINYASR_LIB "")
endif()
if(CHATLY_TINYASR_LIB AND EXISTS "${CHATLY_TINYASR_LIB}")
    message(STATUS "Chatly TinyASR 已启用：${CHATLY_TINYASR_LIB}")
    target_compile_definitions(chatly_core PRIVATE CHATLY_HAS_TINYASR=1)
    target_include_directories(chatly_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../tinyasr-core/include")
    target_link_libraries(chatly_core PUBLIC "${CHATLY_TINYASR_LIB}")
    if(WIN32)
        target_link_libraries(chatly_core PUBLIC ws2_32 userenv ntdll dbghelp)
        if(MINGW OR CMAKE_C_COMPILER MATCHES "zig")
            target_link_libraries(chatly_core PUBLIC unwind)
        endif()
    endif()
else()
    message(STATUS "Chatly TinyASR 静态库未就绪，按桩模式编译（先运行 tinyasr-core/build-clients.sh）")
endif()
add_executable(core_friends_probe tools/friends_probe.c) # 本机 API 联调探针（两个一次性账号、两个核心）
target_include_directories(core_friends_probe PRIVATE src)
target_link_libraries(core_friends_probe PRIVATE chatly_core)
target_compile_options(core_friends_probe PRIVATE ${CHATLY_WARNINGS})
add_executable(core_groups_probe tools/groups_probe.c) # 本机 API 联调探针（三个一次性账号、三个核心）
target_include_directories(core_groups_probe PRIVATE src)
target_link_libraries(core_groups_probe PRIVATE chatly_core)
target_compile_options(core_groups_probe PRIVATE ${CHATLY_WARNINGS})

add_executable(core_live_probe tools/live_probe.c) # 双账号互发验收探针（SC-002 本机演练，含断网/唤醒与对账）
target_include_directories(core_live_probe PRIVATE src)
target_link_libraries(core_live_probe PRIVATE chatly_core)
target_compile_options(core_live_probe PRIVATE ${CHATLY_WARNINGS})
if(WIN32)
    target_link_libraries(core_live_probe PRIVATE ws2_32) # 探针内的 TCP 中继
endif()
