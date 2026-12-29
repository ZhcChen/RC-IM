/* 平台图片解码 Linux 桩（022 T092）：只保证可编译，一律返回不支持（界面显示占位）。见 image.h。 */
#include <string.h>

#include "image.h"

const char *plat_image_backend(void) { return "无"; }

int plat_image_decode_file(const char *path, int max_px, plat_image *out) {
    (void)path;
    (void)max_px;
    memset(out, 0, sizeof *out);
    return PLAT_IMG_UNSUPPORTED;
}
