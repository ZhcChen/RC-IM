/* 本机图片 / 视频首帧的后台解码（022 待修清单：本地缩略图原先在界面线程同步解码）。
 *
 * 一条后台线程按提交顺序解码；界面线程提交、轮询、取消，拿到的 RGBA 自己上传成纹理。
 * 没有 CUI 依赖，ui_tests 直接覆盖。解码用 plat_image_decode_file，失败再试 plat_media_frame（视频首帧），
 * 两者都允许在任意线程调用（见 platform/image.h、platform/media.h）。 */
#pragma once
#include <stdbool.h>

#include "platform/image.h"

typedef struct lthumb_job lthumb_job;

/* 提交一个解码任务（路径 UTF-8，max_px 为最长边上限）。返回任务句柄；内存不足时 NULL。
 * 同步模式（lthumb_set_sync）下返回时已经解完。 */
lthumb_job *lthumb_submit(const char *path, int max_px);

/* 界面线程轮询：没解完返回 false；解完返回 true 并交出结果，句柄随即失效（不要再用）。
 * ok 为 false 表示解不出来（out 清零）。成功时 out 的像素归调用方（plat_image_free）。 */
bool lthumb_poll(lthumb_job *j, bool *ok, plat_image *out);

/* 不再需要结果：没开始的任务直接跳过，在途的解完后丢弃。句柄随即失效。 */
void lthumb_cancel(lthumb_job *j);

/* 无头场景与单测用：同步解码（截图要求确定的帧内容）。默认 false。 */
void lthumb_set_sync(bool on);
