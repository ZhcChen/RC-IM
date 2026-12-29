/* 附件图片编解码：其他平台的桩（022 T032）。一律 CC_IMGC_UNSUPPORTED，附件照原样发送。见 imgcodec.h。 */
#include <string.h>

#include "imgcodec.h"

const char *cc_imgc_backend(void) { return "无"; }

int cc_imgc_probe(const char *path, cc_imgc_info *out) {
    (void)path;
    memset(out, 0, sizeof *out);
    return CC_IMGC_UNSUPPORTED;
}

int cc_imgc_decode(const char *path, int max_edge, cc_imgc_px *out) {
    (void)path;
    (void)max_edge;
    memset(out, 0, sizeof *out);
    return CC_IMGC_UNSUPPORTED;
}

int cc_imgc_encode(const cc_imgc_px *px, bool png, int quality, const char *dst_path) {
    (void)px;
    (void)png;
    (void)quality;
    (void)dst_path;
    return CC_IMGC_UNSUPPORTED;
}
