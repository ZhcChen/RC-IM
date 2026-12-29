/* cui_shot 的宿主接口：给 shot.c 以外的场景文件（scenes_ui.c，022 T090 基础组件）用。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

typedef struct {
    cui_ctx *ui;
    /* 每帧绘制什么：NULL 为主界面 app_frame */
    void (*set_frame)(void (*fn)(cui_ctx *ui));
    void (*frames)(int n);
    void (*shot)(const char *name);
    void (*fail)(const char *scene, const char *what);   /* 场景内断言失败：记录并让 cui_shot 以非 0 退出 */
    /* 上一次 shot 渲染结果里逻辑坐标 (x, y) 的像素（RGBA）；超出画面返回 false */
    bool (*pixel)(float x, float y, unsigned char out[4]);
    /* 改窗口内容区大小（逻辑点，不超过 1280×770）；之后的截图按新大小输出。每个场景开始时复位为 1280×770 */
    void (*resize)(float w, float h);
    /* 本场景经 bridge 发出的消息条数 */
    int (*sent_count)(void);
} shot_host;

typedef struct {
    const char *name;
    void (*run)(const shot_host *h);
} ui_scene;

/* scenes_ui.c */
const ui_scene *ui_scenes(int *count);

/* scenes_auth.c（022 T020 / T021）：每个场景先用 setup 预置假服务，再用该后端新建 ctx 跑 run */
struct fake_backend;
int auth_scene_count(void);
const char *auth_scene_name(int i);
void auth_scene_setup(int i, struct fake_backend *fb);
void auth_scene_run(int i, const shot_host *h);

/* scenes_settings.c（022 T050 本机部分、T053）：同 auth 场景，假服务做应用后端 */
int settings_scene_count(void);
const char *settings_scene_name(int i);
void settings_scene_setup(int i, struct fake_backend *fb);
void settings_scene_run(int i, const shot_host *h);

/* scenes_friends.c（022 T040）：夹具 t040.json，场景里直接用假核心与 bridge 断言 */
struct fake_core;
struct bridge;
int friends_scene_count(void);
const char *friends_scene_name(int i);
void friends_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br);
/* 二维码保存场景用：另存为对话框换成直接给 path（NULL 为取消）；end 恢复原来的文件能力表。返回写出的文件是不是 PNG */
void shot_qr_save_begin(const char *path);
void shot_qr_save_end(void);
bool shot_file_is_png(const char *path);
/* scenes_usersettings.c（022 T050 服务端部分）：夹具 t050.json */
int usersettings_scene_count(void);
const char *usersettings_scene_name(int i);
void usersettings_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br);
/* scenes_account.c（022 T050 账号部分）：夹具 t050.json 的 "account" */
int account_scene_count(void);
const char *account_scene_name(int i);
void account_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br);
/* scenes_groups.c（022 T041）：夹具 t041.json */
int groups_scene_count(void);
const char *groups_scene_name(int i);
void groups_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br);
/* scenes_tools.c（022 T035）：夹具 t041.json（带 tools） */
int tools_scene_count(void);
const char *tools_scene_name(int i);
void tools_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br);
