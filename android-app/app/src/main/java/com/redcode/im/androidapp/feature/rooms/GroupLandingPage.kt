package com.redcode.im.androidapp.feature.rooms

/** 群组页的落地页（外壳按入口选择，v4 路由见 `V4GroupsScreen`）。 */
enum class GroupLandingPage {
    Directory,
    Create,
    Settings,
    Announcement,
    Invitations,

    /** v4：邀请链接加群页（参数为邀请码，可为空 = 粘贴输入）。 */
    JoinLink,
}
