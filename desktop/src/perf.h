/* 渲染性能遥测（仅排查用，默认关闭）。
 *
 * 环境变量 CHATLY_PERF=1 开启：把启动环境（渲染后端、GL_RENDERER、窗口像素、缩放、核数）与逐帧耗时写到
 * <CHATLY_PERF_DIR 或 <数据目录>/logs>/perf-<pid>.log（汇总，约每秒一行）与 perf-<pid>.csv（逐帧）。不进界面，
 * 关闭时每帧只多一次函数调用的空判断。
 * 依赖 CUI 补丁 patches/cui-perf-telemetry.patch 的 cui_app_perf_*。
 *
 * 相关实验开关（chatly_perf_apply_env 在建窗口前 / 建界面后调用，默认值都不改变行为）：
 *   CHATLY_RENDERER=software|gl|auto   强制 CUI 渲染器（等价 CUI_RENDERER=software|opengl）
 *   CHATLY_MOTION=0|1                  0 = reduced_motion（动画直接到位），1 或不设 = 现状
 *   CHATLY_SW_THREADS=n                软件渲染器线程数（等价 CUI_SW_THREADS，模拟少核机器）
 */
#ifndef CHATLY_PERF_H
#define CHATLY_PERF_H

#include <stdbool.h>
#include "cui/cui_app.h"

/* 建窗口之前调用：把 CHATLY_RENDERER / CHATLY_SW_THREADS 转成 CUI 读取的环境变量。 */
void chatly_perf_apply_env(void);
/* 建好界面后调用：应用 CHATLY_MOTION，并在 CHATLY_PERF=1 时打开日志。demo 只是写进启动行。 */
void chatly_perf_start(cui_app *app, bool demo);
/* 每次 cui_app_frame 返回后调用：登记上一帧的渲染数据，并开始计 build。 */
void chatly_perf_frame_begin(cui_app *app);
/* 本轮界面构建（plat_poll + app_frame + dsh_frame）结束后调用。 */
void chatly_perf_frame_built(cui_ctx *ui);
void chatly_perf_stop(void);
bool chatly_perf_enabled(void);

/* 应用代码主动请求重绘的来源统计：tag 用字符串常量（按指针区分）。 */
void chatly_perf_note_redraw(const char *tag);
#define CHATLY_REDRAW(ui, tag) do { chatly_perf_note_redraw(tag); cui_request_redraw(ui); } while (0)

#endif
