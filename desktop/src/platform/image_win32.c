/* 平台图片解码 Windows 实现（022 T092）：WIC（Windows Imaging Component）。见 image.h。
 * 流程：CreateDecoderFromFilename → 第 0 帧（GIF 首帧）→ 转 32bppPBGRA（WIC 的标准格式，预乘，缩放不出色边）→ 需要时
 * IWICBitmapScaler（Fant）缩小 → CopyPixels → 交换 R/B、还原直通 alpha → 读 System.Photo.Orientation（JPEG / TIFF / HEIF 的 EXIF 方向）用
 * plat_image_orient 转正。WebP、HEIC 依赖系统编解码扩展：没装时 WIC 报 WINCODEC_ERR_COMPONENTNOTFOUND，返回
 * PLAT_IMG_UNSUPPORTED（界面显示占位）。每次调用在当前线程 CoInitializeEx（MTA），线程已是 STA 时沿用。 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <objbase.h>
#include <propidl.h>
#include <wincodec.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"

#ifndef WINCODEC_ERR_COMPONENTNOTFOUND
#define WINCODEC_ERR_COMPONENTNOTFOUND ((HRESULT)0x88982F50L)
#endif
#ifndef WINCODEC_ERR_UNKNOWNIMAGEFORMAT
#define WINCODEC_ERR_UNKNOWNIMAGEFORMAT ((HRESULT)0x88982F07L)
#endif

const char *plat_image_backend(void) { return "WIC"; }

static int read_orientation(IWICBitmapFrameDecode *frame) {
    IWICMetadataQueryReader *qr = NULL;
    if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &qr)) || !qr) return 1;
    static const wchar_t *const names[] = { L"System.Photo.Orientation", L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}" };
    int o = 1;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(qr, names[i], &pv))) {
            int v = pv.vt == VT_UI2 ? pv.uiVal : pv.vt == VT_UI4 ? (int)pv.ulVal : pv.vt == VT_I4 ? (int)pv.lVal : 0;
            PropVariantClear(&pv);
            if (v >= 1 && v <= 8) {
                o = v;
                break;
            }
        }
    }
    IWICMetadataQueryReader_Release(qr);
    return o;
}

int plat_image_decode_file(const char *path, int max_px, plat_image *out) {
    memset(out, 0, sizeof *out);
    if (!path || !*path) return PLAT_IMG_IO;
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (wn <= 0) return PLAT_IMG_IO;
    wchar_t *wpath = malloc((size_t)wn * sizeof *wpath);
    if (!wpath) return PLAT_IMG_NOMEM;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wn);
    DWORD attr = GetFileAttributesW(wpath);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        free(wpath);
        return PLAT_IMG_IO;
    }
    HRESULT ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(ci); /* RPC_E_CHANGED_MODE：线程已是 STA，沿用、不配对释放 */
    IWICImagingFactory *f = NULL;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *conv = NULL;
    IWICBitmapScaler *scaler = NULL;
    uint8_t *px = NULL;
    int rc = PLAT_IMG_CORRUPT;
    do {
        HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
        if (FAILED(hr) || !f) {
            rc = PLAT_IMG_UNSUPPORTED;
            break;
        }
        hr = IWICImagingFactory_CreateDecoderFromFilename(f, wpath, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
        if (hr == WINCODEC_ERR_COMPONENTNOTFOUND || hr == WINCODEC_ERR_UNKNOWNIMAGEFORMAT) {
            rc = PLAT_IMG_UNSUPPORTED; /* 不认识的格式，或缺 WebP / HEIF 扩展 */
            break;
        }
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) ||
            hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) {
            rc = PLAT_IMG_IO;
            break;
        }
        if (FAILED(hr) || !dec) break;
        if (FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) || !frame) break; /* 动图只取第一帧 */
        UINT sw = 0, sh = 0;
        if (FAILED(IWICBitmapFrameDecode_GetSize(frame, &sw, &sh)) || sw < 1 || sh < 1) break;
        int orient = read_orientation(frame);
        bool swap = plat_image_orient_swaps(orient);
        int tw, th; /* 转正后的目标尺寸 */
        plat_image_fit(swap ? (int)sh : (int)sw, swap ? (int)sw : (int)sh, max_px, &tw, &th);
        if ((size_t)tw * (size_t)th > PLAT_IMG_MAX_PIXELS) {
            rc = PLAT_IMG_TOO_BIG;
            break;
        }
        int ow = swap ? th : tw, oh = swap ? tw : th; /* 存储方向上的尺寸 */
        if (FAILED(IWICImagingFactory_CreateFormatConverter(f, &conv)) || !conv) break;
        hr = IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppPBGRA,
                                            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) break;
        IWICBitmapSource *srcb = (IWICBitmapSource *)conv;
        if ((UINT)ow != sw || (UINT)oh != sh) {
            if (FAILED(IWICImagingFactory_CreateBitmapScaler(f, &scaler)) || !scaler) break;
            /* 缩放器只喂 PBGRA：Windows CI 实测（2026-12-07），输入为 32bppPRGBA / 32bppRGBA 时 Fant、Linear、Cubic、
             * NearestNeighbor 的输出都上下颠倒（先缓存为 IWICBitmap 也一样），只有 HighQualityCubic 正确；换成 WIC 标准的
             * 32bppPBGRA 后四种模式与 HighQualityCubic 都正确。ui_tests 的缩放方向用例覆盖。 */
            if (FAILED(IWICBitmapScaler_Initialize(scaler, srcb, (UINT)ow, (UINT)oh, WICBitmapInterpolationModeFant))) break;
            srcb = (IWICBitmapSource *)scaler;
        }
        size_t stride = (size_t)ow * 4, size = stride * (size_t)oh;
        px = malloc(size);
        if (!px) {
            rc = PLAT_IMG_NOMEM;
            break;
        }
        if (FAILED(IWICBitmapSource_CopyPixels(srcb, NULL, (UINT)stride, (UINT)size, px))) break; /* 数据损坏在这里才暴露 */
        for (size_t i = 0, n = (size_t)ow * oh * 4; i < n; i += 4) { /* BGRA → RGBA */
            uint8_t t = px[i];
            px[i] = px[i + 2];
            px[i + 2] = t;
        }
        plat_image_unpremultiply(px, (size_t)ow * oh);
        if (orient != 1) {
            int rw = 0, rh = 0;
            uint8_t *r = plat_image_orient(px, ow, oh, orient, &rw, &rh);
            if (!r) {
                rc = PLAT_IMG_NOMEM;
                break;
            }
            free(px);
            px = r;
            ow = rw;
            oh = rh;
        }
        out->w = ow;
        out->h = oh;
        out->rgba = px;
        px = NULL;
        rc = PLAT_IMG_OK;
    } while (0);
    free(px);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (conv) IWICFormatConverter_Release(conv);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (dec) IWICBitmapDecoder_Release(dec);
    if (f) IWICImagingFactory_Release(f);
    if (uninit) CoUninitialize();
    free(wpath);
    return rc;
}
