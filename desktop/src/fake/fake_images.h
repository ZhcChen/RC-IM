/* 假图片来源（022 T092）：给无头截图与离线演示用，不连网络。请求的 version 当作 <dir>/<version> 文件名，
 * 用平台解码器（plat_image_core_decoder，即 ImageIO / WIC）真解码，走与真实核心相同的“请求 → poll 取结果 → 上传纹理”
 * 路径。结果在提交后第 delay_polls 次 poll 时才给出（截图里能看到加载中的首字母占位）；同一缓存键的请求合并。 */
#pragma once
#include <stddef.h>

#include "ui/imgcache.h"

typedef struct fake_images fake_images;

fake_images *fake_images_create(const char *dir, int delay_polls);
void fake_images_destroy(fake_images *f);
void fake_images_source(fake_images *f, imgcache_source *out);
/* 统计：收到的请求数、实际解码次数 */
int fake_images_requests(const fake_images *f);
int fake_images_decodes(const fake_images *f);
/* 某个 version 收到的请求数 */
int fake_images_requests_for(const fake_images *f, const char *version);
/* 某个 version 的结果改成 status（CC_IMAGE_*，不解码）；-1 恢复正常解码 */
void fake_images_set_status(fake_images *f, const char *version, int status);
/* 挂起：该 version 的请求一直不出结果，直到 hold 为 false */
void fake_images_hold(fake_images *f, const char *version, bool hold);
/* 下一次 poll 时多给一条结果（键按 ref 计算，请求号为 req，状态 status，没有像素）：模拟过期 / 串号的结果 */
void fake_images_inject(fake_images *f, const cc_image_ref *ref, cc_req req, int status);
