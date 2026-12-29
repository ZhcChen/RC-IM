/* 三种编译版本的对外身份（022 T060）：显示名（窗口标题、Windows Toast 发送者名、macOS CFBundleDisplayName）、
 * 通知归属后缀（Windows AppUserModelID）与产物文件名尾缀。版本由 CMake RC_EDITION 决定（cc_build_edition），
 * 语言规则在核心 cc_edition_policy_for 与 router_resolve_lang，这里只管名字。纯 C，ui_tests 直接测试。
 *
 *   版本            显示名                 AUMID 后缀   产物尾缀
 *   normal 正常版   Chatly                 ""           ""
 *   es 西语固定版   Chatly ES              "es"         -西语固定版
 *   zh 中文特供版   Chatly 中文特供版      "zh"         -中文特供版
 *
 * 打包脚本 packaging/macos/package.sh 用同一张表写 CFBundleDisplayName（改这里要同步改脚本，ui_tests 有对照）。 */
#pragma once

typedef struct {
    int edition;                 /* CC_EDITION_*（未知按正常版） */
    const char *display_name;
    const char *id_suffix;
    const char *package_suffix;
} app_edition_identity;

void app_edition_identity_for(int edition, app_edition_identity *out);
/* 本次编译的版本（cc_build_edition） */
void app_edition_identity_build(app_edition_identity *out);
