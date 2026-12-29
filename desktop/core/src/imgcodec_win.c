/* 附件图片编解码 Windows 实现（022 T032）：WIC 的 C 接口（COBJMACROS）。见 imgcodec.h。
 * 解码：CreateDecoderFromFilename → 第 0 帧 → 转 32bppPBGRA（缩放器只喂这个格式：Windows CI 实测其他格式会上下颠倒，
 * 见界面层 image_win32.c）→ 需要时 IWICBitmapScaler（Fant）缩小 → CopyPixels → BGRA→RGBA、还原直通 alpha →
 * 按 System.Photo.Orientation 转正。编码：由像素建 32bppBGRA（PNG）或 24bppBGR（JPEG）的内存位图，
 * IWICBitmapEncoder 写文件；JPEG 质量经属性包 ImageQuality。不写元数据，所以没有 EXIF / GPS。
 * 每次调用在当前线程 CoInitializeEx（MTA），线程已是 STA 时沿用。HEIC / WebP 依赖系统扩展，没装时 UNSUPPORTED（照原样发）。 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <propidl.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgcodec.h"

#ifndef WINCODEC_ERR_COMPONENTNOTFOUND
#define WINCODEC_ERR_COMPONENTNOTFOUND ((HRESULT)0x88982F50L)
#endif
#ifndef WINCODEC_ERR_UNKNOWNIMAGEFORMAT
#define WINCODEC_ERR_UNKNOWNIMAGEFORMAT ((HRESULT)0x88982F07L)
#endif

const char *cc_imgc_backend(void) { return "WIC"; }

static wchar_t *wide(const char *s) {
    int n = s ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0) : 0;
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

typedef struct {
    bool uninit;
    IWICImagingFactory *f;
} wic;

static int wic_open(wic *w) {
    memset(w, 0, sizeof *w);
    HRESULT ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    w->uninit = SUCCEEDED(ci); /* RPC_E_CHANGED_MODE：线程已是 STA，沿用、不配对释放 */
    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&w->f);
    if (FAILED(hr) || !w->f) {
        if (w->uninit) CoUninitialize();
        w->uninit = false;
        return CC_IMGC_UNSUPPORTED;
    }
    return CC_IMGC_OK;
}

static void wic_close(wic *w) {
    if (w->f) IWICImagingFactory_Release(w->f);
    if (w->uninit) CoUninitialize();
    memset(w, 0, sizeof *w);
}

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

/* 打开解码器与第 0 帧；成功时 *dec、*frame 由调用方释放 */
static int open_frame(wic *w, const char *path, IWICBitmapDecoder **dec, IWICBitmapFrameDecode **frame) {
    *dec = NULL;
    *frame = NULL;
    wchar_t *wp = wide(path);
    if (!wp) return CC_IMGC_IO;
    DWORD attr = GetFileAttributesW(wp);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        free(wp);
        return CC_IMGC_IO;
    }
    HRESULT hr = IWICImagingFactory_CreateDecoderFromFilename(w->f, wp, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec);
    free(wp);
    if (hr == WINCODEC_ERR_COMPONENTNOTFOUND || hr == WINCODEC_ERR_UNKNOWNIMAGEFORMAT) return CC_IMGC_UNSUPPORTED;
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) ||
        hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
        return CC_IMGC_IO;
    if (FAILED(hr) || !*dec) return CC_IMGC_CORRUPT;
    if (FAILED(IWICBitmapDecoder_GetFrame(*dec, 0, frame)) || !*frame) {
        IWICBitmapDecoder_Release(*dec);
        *dec = NULL;
        return CC_IMGC_CORRUPT;
    }
    return CC_IMGC_OK;
}

static void type_name(IWICBitmapDecoder *dec, char out[8]) {
    out[0] = 0;
    GUID g;
    if (FAILED(IWICBitmapDecoder_GetContainerFormat(dec, &g))) return;
    if (IsEqualGUID(&g, &GUID_ContainerFormatJpeg)) snprintf(out, 8, "jpeg");
    else if (IsEqualGUID(&g, &GUID_ContainerFormatPng)) snprintf(out, 8, "png");
    else if (IsEqualGUID(&g, &GUID_ContainerFormatGif)) snprintf(out, 8, "gif");
    else if (IsEqualGUID(&g, &GUID_ContainerFormatTiff)) snprintf(out, 8, "tiff");
    else if (IsEqualGUID(&g, &GUID_ContainerFormatBmp)) snprintf(out, 8, "bmp");
    else {
        /* HEIF / WebP 的容器 GUID 在旧版 SDK 头里可能没有：按值比较 */
        static const GUID heif = { 0xe1e62521, 0x6787, 0x405b, { 0xa3, 0x39, 0x50, 0x07, 0x15, 0xb5, 0x76, 0x3f } };
        static const GUID webp = { 0xe094b0e2, 0x67f2, 0x45b3, { 0xb0, 0xea, 0x11, 0x53, 0x37, 0xca, 0x7c, 0xf3 } };
        if (IsEqualGUID(&g, &heif)) snprintf(out, 8, "heic");
        else if (IsEqualGUID(&g, &webp)) snprintf(out, 8, "webp");
    }
}

int cc_imgc_probe(const char *path, cc_imgc_info *out) {
    memset(out, 0, sizeof *out);
    wic w;
    int rc = wic_open(&w);
    if (rc) return rc;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    rc = open_frame(&w, path, &dec, &frame);
    if (rc == CC_IMGC_OK) {
        UINT sw = 0, sh = 0, n = 0;
        if (FAILED(IWICBitmapFrameDecode_GetSize(frame, &sw, &sh)) || sw < 1 || sh < 1) rc = CC_IMGC_CORRUPT;
        else {
            bool swap = cc_imgc_orient_swaps(read_orientation(frame));
            out->width = (int)(swap ? sh : sw);
            out->height = (int)(swap ? sw : sh);
            if (FAILED(IWICBitmapDecoder_GetFrameCount(dec, &n)) || n < 1) n = 1;
            out->frames = (int)n;
            type_name(dec, out->type);
        }
        IWICBitmapFrameDecode_Release(frame);
        IWICBitmapDecoder_Release(dec);
    }
    wic_close(&w);
    return rc;
}

int cc_imgc_decode(const char *path, int max_edge, cc_imgc_px *out) {
    memset(out, 0, sizeof *out);
    wic w;
    int rc = wic_open(&w);
    if (rc) return rc;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *conv = NULL;
    IWICBitmapScaler *scaler = NULL;
    uint8_t *px = NULL;
    rc = open_frame(&w, path, &dec, &frame);
    do {
        if (rc) break;
        rc = CC_IMGC_CORRUPT;
        UINT sw = 0, sh = 0;
        if (FAILED(IWICBitmapFrameDecode_GetSize(frame, &sw, &sh)) || sw < 1 || sh < 1) break;
        int orient = read_orientation(frame);
        bool swap = cc_imgc_orient_swaps(orient);
        int tw, th; /* 转正后的目标尺寸 */
        cc_imgc_fit(swap ? (int)sh : (int)sw, swap ? (int)sw : (int)sh, max_edge, &tw, &th);
        int ow = swap ? th : tw, oh = swap ? tw : th; /* 存储方向上的尺寸 */
        if (FAILED(IWICImagingFactory_CreateFormatConverter(w.f, &conv)) || !conv) break;
        if (FAILED(IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppPBGRA,
                                                  WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)))
            break;
        IWICBitmapSource *srcb = (IWICBitmapSource *)conv;
        if ((UINT)ow != sw || (UINT)oh != sh) {
            if (FAILED(IWICImagingFactory_CreateBitmapScaler(w.f, &scaler)) || !scaler) break;
            if (FAILED(IWICBitmapScaler_Initialize(scaler, srcb, (UINT)ow, (UINT)oh, WICBitmapInterpolationModeFant))) break;
            srcb = (IWICBitmapSource *)scaler;
        }
        size_t stride = (size_t)ow * 4, size = stride * (size_t)oh;
        px = malloc(size);
        if (!px) {
            rc = CC_IMGC_NOMEM;
            break;
        }
        if (FAILED(IWICBitmapSource_CopyPixels(srcb, NULL, (UINT)stride, (UINT)size, px))) break;
        for (size_t i = 0; i < size; i += 4) { /* BGRA → RGBA */
            uint8_t t = px[i];
            px[i] = px[i + 2];
            px[i + 2] = t;
        }
        cc_imgc_unpremultiply(px, (size_t)ow * (size_t)oh);
        if (orient != 1) {
            int rw = 0, rh = 0;
            uint8_t *r = cc_imgc_orient(px, ow, oh, orient, &rw, &rh);
            if (!r) {
                rc = CC_IMGC_NOMEM;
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
        rc = CC_IMGC_OK;
    } while (0);
    free(px);
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (conv) IWICFormatConverter_Release(conv);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (dec) IWICBitmapDecoder_Release(dec);
    wic_close(&w);
    return rc;
}

int cc_imgc_encode(const cc_imgc_px *p, bool png, int quality, const char *dst_path) {
    if (!p || !p->rgba || p->w < 1 || p->h < 1 || !dst_path) return CC_IMGC_IO;
    size_t w = (size_t)p->w, h = (size_t)p->h, bpp = png ? 4 : 3;
    size_t stride = (w * bpp + 3) & ~(size_t)3, size = stride * h;
    uint8_t *buf = calloc(size, 1);
    if (!buf) return CC_IMGC_NOMEM;
    for (size_t y = 0; y < h; y++) {
        const uint8_t *s = p->rgba + y * w * 4;
        uint8_t *d = buf + y * stride;
        for (size_t x = 0; x < w; x++, s += 4, d += bpp) {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            if (png) d[3] = s[3];
        }
    }
    wchar_t *wp = wide(dst_path);
    wic wc;
    int rc = wp ? wic_open(&wc) : CC_IMGC_IO;
    if (rc) {
        free(buf);
        free(wp);
        return rc;
    }
    IWICStream *st = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *fr = NULL;
    IPropertyBag2 *bag = NULL;
    rc = CC_IMGC_IO;
    do {
        if (FAILED(IWICImagingFactory_CreateStream(wc.f, &st)) || !st) break;
        if (FAILED(IWICStream_InitializeFromFilename(st, wp, GENERIC_WRITE))) break;
        if (FAILED(IWICImagingFactory_CreateEncoder(wc.f, png ? &GUID_ContainerFormatPng : &GUID_ContainerFormatJpeg, NULL, &enc)) ||
            !enc)
            break;
        if (FAILED(IWICBitmapEncoder_Initialize(enc, (IStream *)st, WICBitmapEncoderNoCache))) break;
        if (FAILED(IWICBitmapEncoder_CreateNewFrame(enc, &fr, &bag)) || !fr) break;
        if (!png && bag) {
            PROPBAG2 opt;
            memset(&opt, 0, sizeof opt);
            opt.pstrName = L"ImageQuality";
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_R4;
            v.fltVal = (float)(quality < 1 ? 1 : quality > 100 ? 100 : quality) / 100.0f;
            IPropertyBag2_Write(bag, 1, &opt, &v); /* 失败按编码器默认质量 */
        }
        if (FAILED(IWICBitmapFrameEncode_Initialize(fr, bag))) break;
        if (FAILED(IWICBitmapFrameEncode_SetSize(fr, (UINT)w, (UINT)h))) break;
        WICPixelFormatGUID fmt = png ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
        WICPixelFormatGUID want = fmt;
        if (FAILED(IWICBitmapFrameEncode_SetPixelFormat(fr, &fmt)) || !IsEqualGUID(&fmt, &want)) break;
        if (FAILED(IWICBitmapFrameEncode_WritePixels(fr, (UINT)h, (UINT)stride, (UINT)size, buf))) break;
        if (FAILED(IWICBitmapFrameEncode_Commit(fr))) break;
        if (FAILED(IWICBitmapEncoder_Commit(enc))) break;
        rc = CC_IMGC_OK;
    } while (0);
    if (bag) IPropertyBag2_Release(bag);
    if (fr) IWICBitmapFrameEncode_Release(fr);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (st) IWICStream_Release(st);
    wic_close(&wc);
    free(buf);
    free(wp);
    return rc;
}
