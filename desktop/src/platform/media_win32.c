/* 平台音视频层 Windows 实现（022 T095）：Media Foundation。见 media.h。
 *   - mfplat.dll / mfreadwrite.dll / mf.dll / d3d11.dll 全部按需加载（LoadLibrary + GetProcAddress）：Windows N 版没装
 *     媒体功能包时程序照常启动，音视频功能返回 PLAT_MEDIA_UNAVAILABLE（界面提示安装媒体功能包）。
 *   - 探测 / 取帧：IMFSourceReader（取帧开视频处理，输出 RGB32），时长取 MF_PD_DURATION，画面尺寸取 MF_MT_FRAME_SIZE，
 *     旋转 MF_MT_VIDEO_ROTATION（90 / 270 时宽高对调，帧按 EXIF 方向 6 / 8 转正）。
 *   - 缩略图：取帧后经 WIC 的 JPEG 编码器写出（ImageQuality）。
 *   - 编码：IMFSinkWriter（MPEG-4 容器，AAC-LC，96 kbps = 12000 字节/秒，同 Android）。
 *   - 播放：IMFMediaEngine（帧服务模式）：语音用 MF_MEDIA_ENGINE_AUDIOONLY；视频建 D3D11 设备（硬件不行退 WARP）+ DXGI
 *     设备管理器，OnVideoStreamTick 有新帧时 TransferVideoFrame 到 BGRA 纹理，拷到 staging 读回。
 *   - 录音：MFEnumDeviceSources（音频采集）→ IMFSourceReader 读 16 位 PCM（工作线程同步读）→ 混成单声道 → 同上 SinkWriter；
 *     权限被系统隐私设置拒绝时激活设备返回 E_ACCESSDENIED（PLAT_MEDIA_DENIED）。
 * 每次调用在当前线程 CoInitializeEx（MTA），线程已是 STA 时沿用。 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#undef GetCurrentTime
#include <initguid.h>
#include <objbase.h>
#include <oleauto.h>
#include <propidl.h>
#include <d3d11.h>
#include <d3d10.h>
#include <mferror.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfmediaengine.h>
#include <wincodec.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform_win_dll.h"
#include "media.h"

/* ---- 按需加载 ---- */
typedef HRESULT(WINAPI *fn_MFStartup)(ULONG, DWORD);
typedef HRESULT(WINAPI *fn_MFCreateAttributes)(IMFAttributes **, UINT32);
typedef HRESULT(WINAPI *fn_MFCreateMediaType)(IMFMediaType **);
typedef HRESULT(WINAPI *fn_MFCreateSample)(IMFSample **);
typedef HRESULT(WINAPI *fn_MFCreateMemoryBuffer)(DWORD, IMFMediaBuffer **);
typedef HRESULT(WINAPI *fn_MFCreateDXGIDeviceManager)(UINT *, IMFDXGIDeviceManager **);
typedef HRESULT(WINAPI *fn_MFCreateSourceReaderFromURL)(LPCWSTR, IMFAttributes *, IMFSourceReader **);
typedef HRESULT(WINAPI *fn_MFCreateSourceReaderFromMediaSource)(IMFMediaSource *, IMFAttributes *, IMFSourceReader **);
typedef HRESULT(WINAPI *fn_MFCreateSinkWriterFromURL)(LPCWSTR, IMFByteStream *, IMFAttributes *, IMFSinkWriter **);
typedef HRESULT(WINAPI *fn_MFEnumDeviceSources)(IMFAttributes *, IMFActivate ***, UINT32 *);
typedef HRESULT(WINAPI *fn_D3D11CreateDevice)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                              ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

static struct {
    bool ok;
    fn_MFCreateAttributes CreateAttributes;
    fn_MFCreateMediaType CreateMediaType;
    fn_MFCreateSample CreateSample;
    fn_MFCreateMemoryBuffer CreateMemoryBuffer;
    fn_MFCreateDXGIDeviceManager CreateDXGIDeviceManager;
    fn_MFCreateSourceReaderFromURL ReaderFromURL;
    fn_MFCreateSourceReaderFromMediaSource ReaderFromSource;
    fn_MFCreateSinkWriterFromURL SinkWriterFromURL;
    fn_MFEnumDeviceSources EnumDeviceSources;
    fn_D3D11CreateDevice D3D11CreateDevice;
} MF;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK mf_init(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o, (void)p, (void)c;
    HMODULE plat = plat_win_load_system_dll(L"mfplat.dll"), rw = plat_win_load_system_dll(L"mfreadwrite.dll");
    HMODULE mf = plat_win_load_system_dll(L"mf.dll"), d3d = plat_win_load_system_dll(L"d3d11.dll");
    if (!plat || !rw) return TRUE;
    fn_MFStartup startup = (fn_MFStartup)(void (*)(void))GetProcAddress(plat, "MFStartup");
    MF.CreateAttributes = (fn_MFCreateAttributes)(void (*)(void))GetProcAddress(plat, "MFCreateAttributes");
    MF.CreateMediaType = (fn_MFCreateMediaType)(void (*)(void))GetProcAddress(plat, "MFCreateMediaType");
    MF.CreateSample = (fn_MFCreateSample)(void (*)(void))GetProcAddress(plat, "MFCreateSample");
    MF.CreateMemoryBuffer = (fn_MFCreateMemoryBuffer)(void (*)(void))GetProcAddress(plat, "MFCreateMemoryBuffer");
    MF.CreateDXGIDeviceManager = (fn_MFCreateDXGIDeviceManager)(void (*)(void))GetProcAddress(plat, "MFCreateDXGIDeviceManager");
    MF.ReaderFromURL = (fn_MFCreateSourceReaderFromURL)(void (*)(void))GetProcAddress(rw, "MFCreateSourceReaderFromURL");
    MF.ReaderFromSource = (fn_MFCreateSourceReaderFromMediaSource)(void (*)(void))GetProcAddress(rw, "MFCreateSourceReaderFromMediaSource");
    MF.SinkWriterFromURL = (fn_MFCreateSinkWriterFromURL)(void (*)(void))GetProcAddress(rw, "MFCreateSinkWriterFromURL");
    if (mf) MF.EnumDeviceSources = (fn_MFEnumDeviceSources)(void (*)(void))GetProcAddress(mf, "MFEnumDeviceSources");
    if (d3d) MF.D3D11CreateDevice = (fn_D3D11CreateDevice)(void (*)(void))GetProcAddress(d3d, "D3D11CreateDevice");
    if (!startup || !MF.CreateAttributes || !MF.CreateMediaType || !MF.CreateSample || !MF.CreateMemoryBuffer || !MF.ReaderFromURL ||
        !MF.SinkWriterFromURL)
        return TRUE;
    MF.ok = SUCCEEDED(startup(MF_VERSION, MFSTARTUP_FULL));
    return TRUE;
}

const char *plat_media_backend(void) { return "MediaFoundation"; }
bool plat_media_available(void) {
    InitOnceExecuteOnce(&g_once, mf_init, NULL, NULL);
    return MF.ok;
}

/* 每次调用的 COM 初始化（MTA；已是 STA 时沿用） */
static bool com_enter(void) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return hr == S_OK || hr == S_FALSE;
}
static void com_leave(bool entered) {
    if (entered) CoUninitialize();
}

static wchar_t *wide(const char *s) {
    if (!s || !*s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static bool readable(const wchar_t *w) {
    DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int rc_of(HRESULT hr) {
    if (hr == E_OUTOFMEMORY) return PLAT_MEDIA_NOMEM;
    if (hr == E_ACCESSDENIED) return PLAT_MEDIA_DENIED;
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) return PLAT_MEDIA_IO;
    if (hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE || hr == MF_E_INVALIDMEDIATYPE || hr == MF_E_UNSUPPORTED_FORMAT ||
        hr == MF_E_INVALIDSTREAMNUMBER || hr == MF_E_TOPO_CODEC_NOT_FOUND)
        return PLAT_MEDIA_UNSUPPORTED;
    return PLAT_MEDIA_FAILED;
}

static int orient_of_rotation(UINT32 rot) { return rot == 90 ? 6 : rot == 180 ? 3 : rot == 270 ? 8 : 1; }

#define READER_VIDEO ((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM)
#define READER_AUDIO ((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM)

int plat_media_probe(const char *path, plat_media_info *out) {
    memset(out, 0, sizeof *out);
    out->duration_ms = -1;
    if (!plat_media_available()) return PLAT_MEDIA_UNAVAILABLE;
    wchar_t *w = wide(path);
    if (!readable(w)) {
        free(w);
        return PLAT_MEDIA_IO;
    }
    bool ce = com_enter();
    IMFSourceReader *r = NULL;
    HRESULT hr = MF.ReaderFromURL(w, NULL, &r);
    free(w);
    int rc = SUCCEEDED(hr) ? PLAT_MEDIA_OK : rc_of(hr);
    if (r) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(r, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION, &v)) &&
            v.vt == VT_UI8)
            out->duration_ms = (int64_t)(v.uhVal.QuadPart / 10000);
        PropVariantClear(&v);
        IMFMediaType *mt = NULL;
        if (SUCCEEDED(IMFSourceReader_GetNativeMediaType(r, READER_VIDEO, 0, &mt)) && mt) {
            UINT64 fs = 0;
            UINT32 rot = 0;
            if (SUCCEEDED(IMFMediaType_GetUINT64(mt, &MF_MT_FRAME_SIZE, &fs))) {
                out->has_video = true;
                out->width = (int)(fs >> 32);
                out->height = (int)(fs & 0xffffffffu);
            }
            IMFMediaType_GetUINT32(mt, &MF_MT_VIDEO_ROTATION, &rot);
            if (rot == 90 || rot == 270) {
                int t = out->width;
                out->width = out->height;
                out->height = t;
            }
            IMFMediaType_Release(mt);
        }
        mt = NULL;
        if (SUCCEEDED(IMFSourceReader_GetNativeMediaType(r, READER_AUDIO, 0, &mt)) && mt) {
            out->has_audio = true;
            IMFMediaType_Release(mt);
        }
        IMFSourceReader_Release(r);
        if (!out->has_audio && !out->has_video) rc = PLAT_MEDIA_UNSUPPORTED;
    }
    com_leave(ce);
    return rc;
}

/* BGRX（行距 pitch，可为负）→ 缩放到 dw×dh 的 RGBA（双线性；只缩小） */
static void scale_bgrx(const BYTE *src, LONG pitch, int sw, int sh, uint8_t *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        float fy = dh > 1 ? (float)y * (float)(sh - 1) / (float)(dh - 1) : 0;
        int y0 = (int)fy, y1 = y0 + 1 < sh ? y0 + 1 : y0;
        float ty = fy - (float)y0;
        for (int x = 0; x < dw; x++) {
            float fx = dw > 1 ? (float)x * (float)(sw - 1) / (float)(dw - 1) : 0;
            int x0 = (int)fx, x1 = x0 + 1 < sw ? x0 + 1 : x0;
            float tx = fx - (float)x0;
            const BYTE *a = src + (LONG_PTR)y0 * pitch + x0 * 4, *b = src + (LONG_PTR)y0 * pitch + x1 * 4;
            const BYTE *c = src + (LONG_PTR)y1 * pitch + x0 * 4, *d = src + (LONG_PTR)y1 * pitch + x1 * 4;
            uint8_t *o = dst + ((size_t)y * (size_t)dw + (size_t)x) * 4;
            for (int k = 0; k < 3; k++) {
                float top = a[k] + (b[k] - a[k]) * tx, bot = c[k] + (d[k] - c[k]) * tx;
                o[2 - k] = (uint8_t)(top + (bot - top) * ty + 0.5f);
            }
            o[3] = 255;
        }
    }
}

int plat_media_frame(const char *path, int64_t at_ms, int max_px, plat_image *out) {
    memset(out, 0, sizeof *out);
    if (!plat_media_available()) return PLAT_MEDIA_UNAVAILABLE;
    wchar_t *w = wide(path);
    if (!readable(w)) {
        free(w);
        return PLAT_MEDIA_IO;
    }
    bool ce = com_enter();
    int rc = PLAT_MEDIA_FAILED;
    IMFAttributes *at = NULL;
    IMFSourceReader *r = NULL;
    IMFMediaType *mt = NULL, *cur = NULL;
    IMFSample *keep = NULL;
    UINT32 rot = 0;
    HRESULT hr = MF.CreateAttributes(&at, 1);
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetUINT32(at, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(hr)) hr = MF.ReaderFromURL(w, at, &r);
    free(w);
    if (SUCCEEDED(hr)) {
        IMFMediaType *nat = NULL;
        if (SUCCEEDED(IMFSourceReader_GetNativeMediaType(r, READER_VIDEO, 0, &nat)) && nat) {
            IMFMediaType_GetUINT32(nat, &MF_MT_VIDEO_ROTATION, &rot);
            IMFMediaType_Release(nat);
        } else hr = MF_E_INVALIDSTREAMNUMBER;
    }
    if (SUCCEEDED(hr)) hr = IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (SUCCEEDED(hr)) hr = IMFSourceReader_SetStreamSelection(r, READER_VIDEO, TRUE);
    if (SUCCEEDED(hr)) hr = MF.CreateMediaType(&mt);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    if (SUCCEEDED(hr)) hr = IMFSourceReader_SetCurrentMediaType(r, READER_VIDEO, NULL, mt);
    if (SUCCEEDED(hr)) hr = IMFSourceReader_GetCurrentMediaType(r, READER_VIDEO, &cur);
    UINT64 fs = 0;
    if (SUCCEEDED(hr)) hr = IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_SIZE, &fs);
    int sw = (int)(fs >> 32), sh = (int)(fs & 0xffffffffu);
    if (SUCCEEDED(hr) && (sw <= 0 || sh <= 0)) hr = MF_E_INVALIDMEDIATYPE;
    if (SUCCEEDED(hr) && at_ms > 0) {
        PROPVARIANT pos;
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = at_ms * 10000;
        static const GUID time_fmt = { 0 }; /* GUID_NULL：100 ns 单位 */
        IMFSourceReader_SetCurrentPosition(r, &time_fmt, &pos);
    }
    /* 读到 at_ms 处（之前最近）的一帧：seek 落在之前的关键帧，往后读到时间戳超过 at_ms 为止 */
    for (int i = 0; SUCCEEDED(hr) && i < 600; i++) {
        DWORD idx = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample *s = NULL;
        hr = IMFSourceReader_ReadSample(r, READER_VIDEO, 0, &idx, &flags, &ts, &s);
        if (FAILED(hr)) break;
        if (s) {
            if (keep && ts > at_ms * 10000) {
                IMFSample_Release(s);
                break;
            }
            if (keep) IMFSample_Release(keep);
            keep = s;
            if (at_ms <= 0) break;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    if (SUCCEEDED(hr) && !keep) hr = MF_E_INVALIDMEDIATYPE;
    if (SUCCEEDED(hr)) {
        IMFMediaBuffer *buf = NULL;
        hr = IMFSample_ConvertToContiguousBuffer(keep, &buf);
        if (SUCCEEDED(hr)) {
            IMF2DBuffer *b2 = NULL;
            BYTE *scan = NULL, *data = NULL;
            LONG pitch = 0;
            DWORD len = 0;
            bool locked_2d = false, locked_1d = false;   /* 按实际加的是哪种锁来解：Lock2D 失败后回退到 Lock 时 b2 仍非空，不能按 b2 判断 */
            if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buf, &IID_IMF2DBuffer, (void **)&b2)) && b2 &&
                SUCCEEDED(IMF2DBuffer_Lock2D(b2, &scan, &pitch))) {
                locked_2d = true;
            } else if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &data, NULL, &len))) {
                locked_1d = true;
                UINT32 st = 0;
                pitch = SUCCEEDED(IMFMediaType_GetUINT32(cur, &MF_MT_DEFAULT_STRIDE, &st)) ? (LONG)(INT32)st : sw * 4;
                scan = pitch < 0 ? data + (size_t)(-pitch) * (size_t)(sh - 1) : data;
                if ((DWORD)((pitch < 0 ? -pitch : pitch) * sh) > len) scan = NULL;
            }
            if (scan) {
                int ow = sw, oh = sh;
                bool swap = rot == 90 || rot == 270;
                /* 先按转正后的尺寸定缩放目标，再缩放、转正 */
                int fw, fh;
                plat_image_fit(swap ? sh : sw, swap ? sw : sh, max_px, &fw, &fh);
                ow = swap ? fh : fw;
                oh = swap ? fw : fh;
                uint8_t *px = malloc((size_t)ow * (size_t)oh * 4);
                if (px) {
                    scale_bgrx(scan, pitch, sw, sh, px, ow, oh);
                    int o = orient_of_rotation(rot);
                    if (o != 1) {
                        int rw = 0, rh = 0;
                        uint8_t *rp = plat_image_orient(px, ow, oh, o, &rw, &rh);
                        free(px);
                        px = rp;
                        ow = rw;
                        oh = rh;
                    }
                }
                if (px) {
                    out->w = ow;
                    out->h = oh;
                    out->rgba = px;
                    rc = PLAT_MEDIA_OK;
                } else rc = PLAT_MEDIA_NOMEM;
            }
            if (locked_2d) IMF2DBuffer_Unlock2D(b2);   /* 不论有没有取到可用的 scan（大小对不上时 scan 为 NULL）都要解锁 */
            else if (locked_1d) IMFMediaBuffer_Unlock(buf);
            if (b2) IMF2DBuffer_Release(b2);
            IMFMediaBuffer_Release(buf);
        }
    }
    if (FAILED(hr)) rc = rc_of(hr);
    if (keep) IMFSample_Release(keep);
    if (cur) IMFMediaType_Release(cur);
    if (mt) IMFMediaType_Release(mt);
    if (r) IMFSourceReader_Release(r);
    if (at) IMFAttributes_Release(at);
    com_leave(ce);
    return rc;
}

/* RGBA → 24bppBGR JPEG（WIC），覆盖 dst */
static HRESULT write_jpeg(const plat_image *img, const wchar_t *dst, float q) {
    IWICImagingFactory *f = NULL;
    IWICStream *st = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *fr = NULL;
    IPropertyBag2 *props = NULL;
    UINT stride = (UINT)img->w * 3;
    BYTE *bgr = malloc((size_t)stride * (size_t)img->h);
    if (!bgr) return E_OUTOFMEMORY;
    for (size_t i = 0, n = (size_t)img->w * (size_t)img->h; i < n; i++) {
        bgr[i * 3] = img->rgba[i * 4 + 2];
        bgr[i * 3 + 1] = img->rgba[i * 4 + 1];
        bgr[i * 3 + 2] = img->rgba[i * 4];
    }
    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateStream(f, &st);
    if (SUCCEEDED(hr)) hr = IWICStream_InitializeFromFilename(st, dst, GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = IWICImagingFactory_CreateEncoder(f, &GUID_ContainerFormatJpeg, NULL, &enc);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Initialize(enc, (IStream *)st, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_CreateNewFrame(enc, &fr, &props);
    if (SUCCEEDED(hr) && props) {
        PROPBAG2 opt;
        memset(&opt, 0, sizeof opt);
        opt.pstrName = (LPOLESTR)L"ImageQuality";
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = q;
        IPropertyBag2_Write(props, 1, &opt, &v);
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Initialize(fr, props);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetSize(fr, (UINT)img->w, (UINT)img->h);
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_SetPixelFormat(fr, &pf);
    if (SUCCEEDED(hr) && !IsEqualGUID(&pf, &GUID_WICPixelFormat24bppBGR)) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_WritePixels(fr, (UINT)img->h, stride, stride * (UINT)img->h, bgr);
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Commit(fr);
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Commit(enc);
    if (props) IPropertyBag2_Release(props);
    if (fr) IWICBitmapFrameEncode_Release(fr);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (st) IWICStream_Release(st);
    if (f) IWICImagingFactory_Release(f);
    free(bgr);
    return hr;
}

int plat_media_thumbnail(const char *src, const char *dst, int max_px, float quality, uint64_t *size) {
    if (size) *size = 0;
    wchar_t *wd = wide(dst);
    if (!wd) return PLAT_MEDIA_IO;
    plat_image img;
    int rc = plat_media_frame(src, 0, max_px, &img);
    if (rc != PLAT_MEDIA_OK) {
        free(wd);
        return rc;
    }
    bool ce = com_enter();
    float qs[2] = { quality, quality * 0.6f };
    rc = PLAT_MEDIA_FAILED;
    for (int i = 0; i < 2; i++) {
        HRESULT hr = write_jpeg(&img, wd, qs[i]);
        if (FAILED(hr)) {
            rc = rc_of(hr) == PLAT_MEDIA_FAILED ? PLAT_MEDIA_IO : rc_of(hr);
            break;
        }
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExW(wd, GetFileExInfoStandard, &fa)) {
            rc = PLAT_MEDIA_IO;
            break;
        }
        uint64_t n = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        if (n <= PLAT_VIDEO_THUMB_MAX_BYTES) {
            if (size) *size = n;
            rc = PLAT_MEDIA_OK;
            break;
        }
    }
    com_leave(ce);
    if (rc != PLAT_MEDIA_OK) DeleteFileW(wd);
    free(wd);
    plat_image_free(&img);
    return rc;
}

/* ---- AAC 编码（SinkWriter） ---- */
static HRESULT audio_type(IMFMediaType **out, bool aac, int rate) {
    IMFMediaType *t = NULL;
    HRESULT hr = MF.CreateMediaType(&t);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, aac ? &MFAudioFormat_AAC : &MFAudioFormat_PCM);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)rate);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_NUM_CHANNELS, 1);
    if (SUCCEEDED(hr)) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, aac ? PLAT_VOICE_BITRATE / 8 : (UINT32)rate * 2);
    if (SUCCEEDED(hr) && !aac) hr = IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 2);
    if (FAILED(hr) && t) {
        IMFMediaType_Release(t);
        t = NULL;
    }
    *out = t;
    return hr;
}

typedef struct {
    IMFSinkWriter *w;
    DWORD si;
    int rate;
    LONGLONG frames; /* 已写的帧数（时间戳） */
} aac_writer;

static HRESULT aac_open(aac_writer *a, const wchar_t *dst, int rate) {
    memset(a, 0, sizeof *a);
    a->rate = rate;
    IMFAttributes *at = NULL;
    IMFMediaType *o = NULL, *in = NULL;
    HRESULT hr = MF.CreateAttributes(&at, 1);
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetGUID(at, &MF_TRANSCODE_CONTAINERTYPE, &MFTranscodeContainerType_MPEG4);
    if (SUCCEEDED(hr)) hr = MF.SinkWriterFromURL(dst, NULL, at, &a->w);
    if (SUCCEEDED(hr)) hr = audio_type(&o, true, rate);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_AddStream(a->w, o, &a->si);
    if (SUCCEEDED(hr)) hr = audio_type(&in, false, rate);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_SetInputMediaType(a->w, a->si, in, NULL);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_BeginWriting(a->w);
    if (in) IMFMediaType_Release(in);
    if (o) IMFMediaType_Release(o);
    if (at) IMFAttributes_Release(at);
    if (FAILED(hr) && a->w) {
        IMFSinkWriter_Release(a->w);
        a->w = NULL;
    }
    return hr;
}

static HRESULT aac_write(aac_writer *a, const int16_t *pcm, size_t n) {
    IMFMediaBuffer *b = NULL;
    IMFSample *s = NULL;
    BYTE *p = NULL;
    DWORD bytes = (DWORD)(n * 2);
    HRESULT hr = MF.CreateMemoryBuffer(bytes, &b);
    if (SUCCEEDED(hr)) hr = IMFMediaBuffer_Lock(b, &p, NULL, NULL);
    if (SUCCEEDED(hr)) {
        memcpy(p, pcm, bytes);
        IMFMediaBuffer_Unlock(b);
        hr = IMFMediaBuffer_SetCurrentLength(b, bytes);
    }
    if (SUCCEEDED(hr)) hr = MF.CreateSample(&s);
    if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(s, b);
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleTime(s, a->frames * 10000000LL / a->rate);
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleDuration(s, (LONGLONG)n * 10000000LL / a->rate);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_WriteSample(a->w, a->si, s);
    if (SUCCEEDED(hr)) a->frames += (LONGLONG)n;
    if (s) IMFSample_Release(s);
    if (b) IMFMediaBuffer_Release(b);
    return hr;
}

static HRESULT aac_close(aac_writer *a, bool finalize) {
    HRESULT hr = S_OK;
    if (!a->w) return E_FAIL;
    if (finalize) hr = IMFSinkWriter_Finalize(a->w);
    IMFSinkWriter_Release(a->w);
    a->w = NULL;
    return hr;
}

int plat_media_aac_encode(const char *dst, const int16_t *pcm, size_t frames, int rate) {
    if (!pcm || !frames || rate <= 0) return PLAT_MEDIA_IO;
    if (!plat_media_available()) return PLAT_MEDIA_UNAVAILABLE;
    wchar_t *wd = wide(dst);
    if (!wd) return PLAT_MEDIA_IO;
    bool ce = com_enter();
    aac_writer a;
    HRESULT hr = aac_open(&a, wd, rate);
    for (size_t off = 0; SUCCEEDED(hr) && off < frames;) {
        size_t n = frames - off > 4096 ? 4096 : frames - off;
        hr = aac_write(&a, pcm + off, n);
        off += n;
    }
    HRESULT hc = a.w ? aac_close(&a, SUCCEEDED(hr)) : S_OK;
    if (SUCCEEDED(hr)) hr = hc;
    com_leave(ce);
    if (FAILED(hr)) DeleteFileW(wd);
    free(wd);
    return SUCCEEDED(hr) ? PLAT_MEDIA_OK : rc_of(hr);
}

/* ---- 播放器（IMFMediaEngine） ---- */
typedef struct {
    IMFMediaEngineNotifyVtbl *lpVtbl;
    LONG ref;
} notify_obj;
static HRESULT STDMETHODCALLTYPE nt_qi(IMFMediaEngineNotify *This, REFIID riid, void **pp) {
    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IMFMediaEngineNotify)) {
        *pp = This;
        InterlockedIncrement(&((notify_obj *)This)->ref);
        return S_OK;
    }
    *pp = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE nt_addref(IMFMediaEngineNotify *This) { return (ULONG)InterlockedIncrement(&((notify_obj *)This)->ref); }
static ULONG STDMETHODCALLTYPE nt_release(IMFMediaEngineNotify *This) {
    LONG n = InterlockedDecrement(&((notify_obj *)This)->ref);
    if (n == 0) free(This);
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE nt_event(IMFMediaEngineNotify *This, DWORD ev, DWORD_PTR a, DWORD b) {
    (void)This, (void)ev, (void)a, (void)b;
    return S_OK; /* 状态一律在界面线程轮询（IsPaused / IsEnded / GetError） */
}
static IMFMediaEngineNotifyVtbl g_notify_vt = { nt_qi, nt_addref, nt_release, nt_event };

struct plat_player {
    IMFMediaEngine *eng;
    notify_obj *notify;
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    IMFDXGIDeviceManager *mgr;
    ID3D11Texture2D *tex, *stage;
    int tw, th;
    bool video, want_play;
    int pw, ph;   /* 探测到的转正后尺寸 */
    int orient;
    uint8_t *buf;
    int w, h;
    bool com;
};

static bool make_d3d(plat_player *p) {
    if (!MF.D3D11CreateDevice || !MF.CreateDXGIDeviceManager) return false;
    UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    static const D3D_FEATURE_LEVEL lv[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3 };
    HRESULT hr = MF.D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, lv, 4, D3D11_SDK_VERSION, &p->dev, NULL, &p->ctx);
    if (FAILED(hr)) hr = MF.D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, flags, lv, 4, D3D11_SDK_VERSION, &p->dev, NULL, &p->ctx);
    if (FAILED(hr)) return false;
    ID3D10Multithread *mt = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(p->dev, &IID_ID3D10Multithread, (void **)&mt)) && mt) {
        ID3D10Multithread_SetMultithreadProtected(mt, TRUE);
        ID3D10Multithread_Release(mt);
    }
    UINT token = 0;
    if (FAILED(MF.CreateDXGIDeviceManager(&token, &p->mgr))) return false;
    return SUCCEEDED(IMFDXGIDeviceManager_ResetDevice(p->mgr, (IUnknown *)p->dev, token));
}

plat_player *plat_player_open(const char *path, bool video, int *err) {
    if (err) *err = PLAT_MEDIA_OK;
    if (!plat_media_available()) {
        if (err) *err = PLAT_MEDIA_UNAVAILABLE;
        return NULL;
    }
    plat_media_info mi;
    int rc = plat_media_probe(path, &mi);
    if (rc != PLAT_MEDIA_OK) {
        if (err) *err = rc;
        return NULL;
    }
    plat_player *p = calloc(1, sizeof *p);
    wchar_t *w = wide(path);
    BSTR url = w ? SysAllocString(w) : NULL;
    free(w);
    if (!p || !url) {
        free(p);
        SysFreeString(url);
        if (err) *err = PLAT_MEDIA_NOMEM;
        return NULL;
    }
    p->com = com_enter();
    p->video = video && mi.has_video;
    p->pw = mi.width;
    p->ph = mi.height;
    p->orient = 1;
    if (p->video) { /* 旋转元数据（引擎没转正时按它转） */
        wchar_t *wp = wide(path);
        IMFSourceReader *r = NULL;
        IMFMediaType *nat = NULL;
        UINT32 rot = 0;
        if (wp && SUCCEEDED(MF.ReaderFromURL(wp, NULL, &r)) && SUCCEEDED(IMFSourceReader_GetNativeMediaType(r, READER_VIDEO, 0, &nat))) {
            IMFMediaType_GetUINT32(nat, &MF_MT_VIDEO_ROTATION, &rot);
            IMFMediaType_Release(nat);
        }
        if (r) IMFSourceReader_Release(r);
        free(wp);
        p->orient = orient_of_rotation(rot);
    }
    IMFAttributes *at = NULL;
    IMFMediaEngineClassFactory *f = NULL;
    HRESULT hr = MF.CreateAttributes(&at, 3);
    if (SUCCEEDED(hr)) {
        p->notify = calloc(1, sizeof *p->notify);
        if (p->notify) {
            p->notify->lpVtbl = &g_notify_vt;
            p->notify->ref = 1;
            hr = IMFAttributes_SetUnknown(at, &MF_MEDIA_ENGINE_CALLBACK, (IUnknown *)p->notify);
        } else hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr) && p->video) {
        if (!make_d3d(p)) hr = E_FAIL;
        if (SUCCEEDED(hr)) hr = IMFAttributes_SetUnknown(at, &MF_MEDIA_ENGINE_DXGI_MANAGER, (IUnknown *)p->mgr);
        if (SUCCEEDED(hr)) hr = IMFAttributes_SetUINT32(at, &MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
    }
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(&CLSID_MFMediaEngineClassFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IMFMediaEngineClassFactory, (void **)&f);
    if (SUCCEEDED(hr)) hr = IMFMediaEngineClassFactory_CreateInstance(f, p->video ? 0 : MF_MEDIA_ENGINE_AUDIOONLY, at, &p->eng);
    if (SUCCEEDED(hr)) hr = IMFMediaEngine_SetSource(p->eng, url);
    if (SUCCEEDED(hr)) IMFMediaEngine_SetAutoPlay(p->eng, FALSE);
    if (f) IMFMediaEngineClassFactory_Release(f);
    if (at) IMFAttributes_Release(at);
    SysFreeString(url);
    if (FAILED(hr)) {
        if (err) *err = rc_of(hr);
        plat_player_close(p);
        return NULL;
    }
    return p;
}

void plat_player_close(plat_player *p) {
    if (!p) return;
    if (p->eng) {
        IMFMediaEngine_Shutdown(p->eng);
        IMFMediaEngine_Release(p->eng);
    }
    if (p->notify) IMFMediaEngineNotify_Release((IMFMediaEngineNotify *)p->notify);
    if (p->stage) ID3D11Texture2D_Release(p->stage);
    if (p->tex) ID3D11Texture2D_Release(p->tex);
    if (p->mgr) IMFDXGIDeviceManager_Release(p->mgr);
    if (p->ctx) ID3D11DeviceContext_Release(p->ctx);
    if (p->dev) ID3D11Device_Release(p->dev);
    com_leave(p->com);
    free(p->buf);
    free(p);
}

void plat_player_play(plat_player *p) {
    if (!p || !p->eng) return;
    if (IMFMediaEngine_IsEnded(p->eng)) IMFMediaEngine_SetCurrentTime(p->eng, 0);
    p->want_play = true;
    IMFMediaEngine_Play(p->eng);
}
void plat_player_pause(plat_player *p) {
    if (!p || !p->eng) return;
    p->want_play = false;
    IMFMediaEngine_Pause(p->eng);
}
void plat_player_seek(plat_player *p, int64_t ms) {
    if (p && p->eng) IMFMediaEngine_SetCurrentTime(p->eng, (double)(ms < 0 ? 0 : ms) / 1000.0);
}
void plat_player_set_volume(plat_player *p, float v) {
    if (p && p->eng) IMFMediaEngine_SetVolume(p->eng, v < 0 ? 0 : v > 1 ? 1 : v);
}

int plat_player_state(plat_player *p) {
    if (!p || !p->eng) return PLAT_PLAYER_FAILED;
    IMFMediaError *e = NULL;
    if (SUCCEEDED(IMFMediaEngine_GetError(p->eng, &e)) && e) {
        USHORT code = IMFMediaError_GetErrorCode(e);
        IMFMediaError_Release(e);
        if (code != MF_MEDIA_ENGINE_ERR_NOERROR) return PLAT_PLAYER_FAILED;
    }
    if (IMFMediaEngine_GetReadyState(p->eng) < MF_MEDIA_ENGINE_READY_HAVE_METADATA) return PLAT_PLAYER_LOADING;
    if (IMFMediaEngine_IsEnded(p->eng)) return p->want_play ? PLAT_PLAYER_ENDED : PLAT_PLAYER_PAUSED;
    return IMFMediaEngine_IsPaused(p->eng) ? PLAT_PLAYER_PAUSED : PLAT_PLAYER_PLAYING;
}

int64_t plat_player_position(plat_player *p) {
    if (!p || !p->eng) return 0;
    double t = IMFMediaEngine_GetCurrentTime(p->eng);
    return isfinite(t) && t > 0 ? (int64_t)llround(t * 1000.0) : 0;
}

int64_t plat_player_duration(plat_player *p) {
    if (!p || !p->eng) return -1;
    double d = IMFMediaEngine_GetDuration(p->eng);
    return isfinite(d) && d > 0 ? (int64_t)llround(d * 1000.0) : -1;
}

static bool ensure_tex(plat_player *p, int w, int h) {
    if (p->tex && p->tw == w && p->th == h) return true;
    if (p->tex) ID3D11Texture2D_Release(p->tex);
    if (p->stage) ID3D11Texture2D_Release(p->stage);
    p->tex = p->stage = NULL;
    D3D11_TEXTURE2D_DESC d;
    memset(&d, 0, sizeof d);
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(p->dev, &d, NULL, &p->tex))) return false;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(p->dev, &d, NULL, &p->stage))) return false;
    p->tw = w;
    p->th = h;
    return true;
}

bool plat_player_frame(plat_player *p, int *w, int *h, const uint8_t **rgba) {
    if (!p || !p->eng || !p->video || !p->dev) return false;
    LONGLONG pts = 0;
    if (IMFMediaEngine_OnVideoStreamTick(p->eng, &pts) != S_OK) return false;
    DWORD vw = 0, vh = 0;
    if (FAILED(IMFMediaEngine_GetNativeVideoSize(p->eng, &vw, &vh)) || !vw || !vh) return false;
    if (!ensure_tex(p, (int)vw, (int)vh)) return false;
    RECT dst = { 0, 0, (LONG)vw, (LONG)vh };
    MFARGB border = { 0, 0, 0, 255 };
    if (FAILED(IMFMediaEngine_TransferVideoFrame(p->eng, (IUnknown *)p->tex, NULL, &dst, &border))) return false;
    ID3D11DeviceContext_CopyResource(p->ctx, (ID3D11Resource *)p->stage, (ID3D11Resource *)p->tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(p->ctx, (ID3D11Resource *)p->stage, 0, D3D11_MAP_READ, 0, &m))) return false;
    uint8_t *tmp = malloc((size_t)vw * (size_t)vh * 4);
    if (tmp) {
        for (DWORD y = 0; y < vh; y++) {
            const uint8_t *s = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
            uint8_t *d = tmp + (size_t)y * vw * 4;
            for (DWORD x = 0; x < vw; x++, s += 4, d += 4) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = 255;
            }
        }
    }
    ID3D11DeviceContext_Unmap(p->ctx, (ID3D11Resource *)p->stage, 0);
    if (!tmp) return false;
    int ow = (int)vw, oh = (int)vh;
    /* 引擎给的是没转正的画面（与探测到的转正后尺寸宽高对调）时，按旋转转正 */
    if (p->orient != 1 && p->pw != p->ph && p->pw == (int)vh && p->ph == (int)vw) {
        int rw = 0, rh = 0;
        uint8_t *r = plat_image_orient(tmp, ow, oh, p->orient, &rw, &rh);
        free(tmp);
        if (!r) return false;
        tmp = r;
        ow = rw;
        oh = rh;
    }
    free(p->buf);
    p->buf = tmp;
    p->w = ow;
    p->h = oh;
    *w = ow;
    *h = oh;
    *rgba = tmp;
    return true;
}

void plat_media_pump(double seconds) {
    if (seconds > 0) Sleep((DWORD)(seconds * 1000));
}

/* ---- 录音 ---- */
int plat_mic_permission(void) { return PLAT_MIC_GRANTED; } /* 系统隐私设置拒绝时在开始录音时才知道（PLAT_MEDIA_DENIED） */
void plat_mic_request(void) {}

/* 所有权：界面与录音线程各持一份引用（refs 初值 2），谁最后放手谁释放。线程可能卡在同步的 ReadSample / ActivateObject 里，
 * 界面不能无限等它：停止、取消、启动超时都只等有限时间，超时就标 abandoned 并放手，线程回来后自己收尾（含删掉半成品文件）。 */
#define REC_INIT_PENDING (-1)
#define REC_JOIN_MS 2000
struct plat_recorder {
    HANDLE th, ready;
    volatile LONG stop;       /* 1 停止并写完，2 取消 */
    volatile LONG level;      /* 音量 × 1000 */
    volatile LONG64 frames;
    volatile LONG refs;       /* 界面一份、线程一份 */
    volatile LONG abandoned;  /* 界面放弃等待：线程收尾时删掉文件 */
    volatile LONG init_rc;    /* REC_INIT_PENDING 表示还没定；线程与启动超时用 CAS 抢，先到先得 */
    int rate;
    wchar_t *path;
};

static void rec_free(plat_recorder *r) {
    if (r->th) CloseHandle(r->th);
    if (r->ready) CloseHandle(r->ready);
    free(r->path);
    free(r);
}
static void rec_unref(plat_recorder *r) {
    if (InterlockedDecrement(&r->refs) == 0) rec_free(r);
}

static DWORD WINAPI rec_thread(LPVOID arg) {
    plat_recorder *r = arg;
    bool ce = com_enter();
    IMFAttributes *at = NULL;
    IMFActivate **devs = NULL;
    UINT32 nd = 0;
    IMFMediaSource *src = NULL;
    IMFSourceReader *rd = NULL;
    IMFMediaType *mt = NULL, *cur = NULL;
    aac_writer a;
    memset(&a, 0, sizeof a);
    int rc = PLAT_MEDIA_OK;
    UINT32 ch = 1, rate = 0;
    HRESULT hr = MF.EnumDeviceSources && MF.ReaderFromSource ? MF.CreateAttributes(&at, 1) : E_FAIL;
    if (SUCCEEDED(hr)) hr = IMFAttributes_SetGUID(at, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID);
    if (SUCCEEDED(hr)) hr = MF.EnumDeviceSources(at, &devs, &nd);
    if (SUCCEEDED(hr) && nd == 0) rc = PLAT_MEDIA_NO_DEVICE;
    if (SUCCEEDED(hr) && nd > 0) hr = IMFActivate_ActivateObject(devs[0], &IID_IMFMediaSource, (void **)&src);
    if (SUCCEEDED(hr) && src) hr = MF.ReaderFromSource(src, NULL, &rd);
    if (SUCCEEDED(hr) && rd) hr = MF.CreateMediaType(&mt);
    if (SUCCEEDED(hr) && mt) {
        IMFMediaType_SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
        IMFMediaType_SetGUID(mt, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
        IMFMediaType_SetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        hr = IMFSourceReader_SetCurrentMediaType(rd, READER_AUDIO, NULL, mt);
    }
    if (SUCCEEDED(hr) && rd) hr = IMFSourceReader_GetCurrentMediaType(rd, READER_AUDIO, &cur);
    if (SUCCEEDED(hr) && cur) {
        IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_NUM_CHANNELS, &ch);
        IMFMediaType_GetUINT32(cur, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        if (ch < 1 || (rate != 44100 && rate != 48000)) hr = MF_E_INVALIDMEDIATYPE; /* AAC 编码器只收 44.1 / 48 kHz */
    }
    if (SUCCEEDED(hr) && rc == PLAT_MEDIA_OK && rd) hr = aac_open(&a, r->path, (int)rate);
    if (FAILED(hr)) rc = rc_of(hr);
    if (rc == PLAT_MEDIA_OK && !rd) rc = PLAT_MEDIA_NO_DEVICE;
    r->rate = (int)rate;
    /* 与 plat_rec_start 的超时抢结果：超时先定了就当失败，不再录（界面已经放弃并回收了这次启动） */
    LONG prev = InterlockedCompareExchange(&r->init_rc, rc, REC_INIT_PENDING);
    if (prev != REC_INIT_PENDING) rc = PLAT_MEDIA_FAILED;
    SetEvent(r->ready);
    int16_t *mono = NULL;
    size_t cap = 0;
    while (rc == PLAT_MEDIA_OK && !r->stop) {
        DWORD idx = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample *s = NULL;
        hr = IMFSourceReader_ReadSample(rd, READER_AUDIO, 0, &idx, &flags, &ts, &s);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
        if (!s) continue;
        IMFMediaBuffer *b = NULL;
        BYTE *p = NULL;
        DWORD len = 0;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(s, &b)) && SUCCEEDED(IMFMediaBuffer_Lock(b, &p, NULL, &len))) {
            size_t n = len / (2 * ch);
            if (n > cap) {
                int16_t *nm = realloc(mono, n * sizeof *mono);
                if (nm) {
                    mono = nm;
                    cap = n;
                }
            }
            if (n <= cap) {
                const int16_t *in = (const int16_t *)p;
                double sq = 0;
                for (size_t i = 0; i < n; i++) {
                    int sum = 0;
                    for (UINT32 c = 0; c < ch; c++) sum += in[i * ch + c];
                    mono[i] = (int16_t)(sum / (int)ch);
                    sq += (double)mono[i] * mono[i];
                }
                double rms = n ? sqrt(sq / (double)n) / 32768.0 : 0;
                double db = rms > 0 ? 20 * log10(rms) : -100;
                double lv = (db + 50) / 50;
                InterlockedExchange(&r->level, (LONG)((lv < 0 ? 0 : lv > 1 ? 1 : lv) * 1000));
                if (n && SUCCEEDED(aac_write(&a, mono, n))) InterlockedExchange64(&r->frames, a.frames);
            }
            IMFMediaBuffer_Unlock(b);
        }
        if (b) IMFMediaBuffer_Release(b);
        IMFSample_Release(s);
        if ((int64_t)a.frames * 1000 / (rate ? rate : 1) > PLAT_VOICE_MAX_MS + 1000) break; /* 界面到点会停；兜底 */
    }
    free(mono);
    if (a.w) aac_close(&a, r->stop != 2);
    if (cur) IMFMediaType_Release(cur);
    if (mt) IMFMediaType_Release(mt);
    if (rd) IMFSourceReader_Release(rd);
    if (src) {
        IMFMediaSource_Shutdown(src);
        IMFMediaSource_Release(src);
    }
    for (UINT32 i = 0; i < nd; i++) IMFActivate_Release(devs[i]);
    CoTaskMemFree(devs);
    if (at) IMFAttributes_Release(at);
    com_leave(ce);
    if (r->abandoned || r->stop == 2) DeleteFileW(r->path);   /* 文件此时已关闭；界面放弃了的半成品留着没人用 */
    rec_unref(r);   /* 这之后不能再碰 r */
    return 0;
}

plat_recorder *plat_rec_start(const char *dst, int *err) {
    if (err) *err = PLAT_MEDIA_OK;
    if (!dst || !dst[0]) {   /* 空路径：直接失败 */
        if (err) *err = PLAT_MEDIA_IO;
        return NULL;
    }
    if (!plat_media_available()) {
        if (err) *err = PLAT_MEDIA_UNAVAILABLE;
        return NULL;
    }
    plat_recorder *r = calloc(1, sizeof *r);
    if (!r) {
        if (err) *err = PLAT_MEDIA_NOMEM;
        return NULL;
    }
    r->refs = 2;
    r->init_rc = REC_INIT_PENDING;
    if (!(r->path = wide(dst)) || !(r->ready = CreateEventW(NULL, TRUE, FALSE, NULL))) {
        r->refs = 1;   /* 没有线程：只剩界面这一份 */
        rec_unref(r);
        if (err) *err = PLAT_MEDIA_NOMEM;
        return NULL;
    }
    r->th = CreateThread(NULL, 0, rec_thread, r, 0, NULL);
    if (!r->th) {
        r->refs = 1;
        rec_unref(r);
        if (err) *err = PLAT_MEDIA_FAILED;
        return NULL;
    }
    int rc;
    if (WaitForSingleObject(r->ready, 5000) == WAIT_OBJECT_0) {
        rc = (int)r->init_rc;
    } else {   /* 启动超时：和线程抢结果，抢到就按失败收场，线程之后发现结果已定会自己退出 */
        LONG prev = InterlockedCompareExchange(&r->init_rc, PLAT_MEDIA_FAILED, REC_INIT_PENDING);
        rc = prev == REC_INIT_PENDING ? PLAT_MEDIA_FAILED : (int)prev;
    }
    if (rc != PLAT_MEDIA_OK) {
        InterlockedExchange(&r->stop, 2);
        InterlockedExchange(&r->abandoned, 1);   /* 线程若还在跑，收尾时删文件 */
        if (WaitForSingleObject(r->th, REC_JOIN_MS) == WAIT_OBJECT_0) DeleteFileW(r->path);
        if (err) *err = rc;
        rec_unref(r);
        return NULL;
    }
    return r;
}

float plat_rec_level(plat_recorder *r) { return r ? (float)r->level / 1000.0f : 0; }
int64_t plat_rec_elapsed(plat_recorder *r) { return r && r->rate > 0 ? (int64_t)r->frames * 1000 / r->rate : 0; }

int plat_rec_stop(plat_recorder *r, int64_t *duration_ms) {
    if (duration_ms) *duration_ms = 0;
    if (!r) return PLAT_MEDIA_FAILED;
    InterlockedExchange(&r->stop, 1);
    if (WaitForSingleObject(r->th, REC_JOIN_MS) != WAIT_OBJECT_0) {   /* 线程卡住：不等了，文件没写完，线程回来后删掉 */
        InterlockedExchange(&r->abandoned, 1);
        InterlockedExchange(&r->stop, 2);
        rec_unref(r);
        return PLAT_MEDIA_FAILED;
    }
    if (duration_ms) *duration_ms = plat_rec_elapsed(r);
    rec_unref(r);
    return PLAT_MEDIA_OK;
}

void plat_rec_cancel(plat_recorder *r) {
    if (!r) return;
    InterlockedExchange(&r->stop, 2);
    InterlockedExchange(&r->abandoned, 1);
    if (WaitForSingleObject(r->th, REC_JOIN_MS) == WAIT_OBJECT_0) DeleteFileW(r->path);   /* 线程没退就让它收尾时删 */
    rec_unref(r);
}

int plat_media_decode_pcm16k(const char *path, float **out_pcm, size_t *out_frames) {
    if (out_pcm) *out_pcm = NULL;
    if (out_frames) *out_frames = 0;
    if (!path || !path[0] || !out_pcm || !out_frames) return PLAT_MEDIA_IO;
    if (plat_media_wav_pcm16k(path, out_pcm, out_frames) == PLAT_MEDIA_OK) return PLAT_MEDIA_OK;
    if (!plat_media_available()) return PLAT_MEDIA_UNAVAILABLE;

    wchar_t *wpath = wide(path);
    if (!wpath) return PLAT_MEDIA_NOMEM;
    if (!readable(wpath)) {
        free(wpath);
        return PLAT_MEDIA_IO;
    }

    bool entered = com_enter();
    IMFSourceReader *reader = NULL;
    IMFMediaType *req_mt = NULL, *cur_mt = NULL;
    float *mono = NULL;
    int rc = PLAT_MEDIA_FAILED;

    HRESULT hr = MF.ReaderFromURL(wpath, NULL, &reader);
    free(wpath);
    if (FAILED(hr) || !reader) {
        rc = PLAT_MEDIA_UNSUPPORTED;
        goto cleanup;
    }
    IMFSourceReader_SetStreamSelection(reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    hr = IMFSourceReader_SetStreamSelection(reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(hr)) {
        rc = PLAT_MEDIA_UNSUPPORTED;
        goto cleanup;
    }
    hr = MF.CreateMediaType(&req_mt);
    if (FAILED(hr) || !req_mt) goto cleanup;
    IMFMediaType_SetGUID(req_mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    IMFMediaType_SetGUID(req_mt, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
    IMFMediaType_SetUINT32(req_mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    hr = IMFSourceReader_SetCurrentMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, req_mt);
    if (FAILED(hr)) {
        rc = PLAT_MEDIA_UNSUPPORTED;
        goto cleanup;
    }
    hr = IMFSourceReader_GetCurrentMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &cur_mt);
    if (FAILED(hr) || !cur_mt) goto cleanup;
    UINT32 rate = 0, ch = 0;
    IMFMediaType_GetUINT32(cur_mt, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    IMFMediaType_GetUINT32(cur_mt, &MF_MT_AUDIO_NUM_CHANNELS, &ch);
    if (rate == 0 || ch == 0) {
        rc = PLAT_MEDIA_UNSUPPORTED;
        goto cleanup;
    }

    size_t cap = (size_t)rate * 8u, len = 0;
    mono = malloc(cap * sizeof(float));
    if (!mono) {
        rc = PLAT_MEDIA_NOMEM;
        goto cleanup;
    }
    float inv = 1.0f / (32768.0f * (float)ch);
    for (;;) {
        DWORD flags = 0;
        IMFSample *sample = NULL;
        hr = IMFSourceReader_ReadSample(reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, NULL, &flags, NULL, &sample);
        if (FAILED(hr)) break;
        if (sample) {
            IMFMediaBuffer *mb = NULL;
            if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &mb)) && mb) {
                BYTE *ptr = NULL;
                DWORD nbytes = 0;
                if (SUCCEEDED(IMFMediaBuffer_Lock(mb, &ptr, NULL, &nbytes)) && ptr && nbytes > 0) {
                    size_t frames = nbytes / (ch * 2u);
                    if (len + frames > cap) {
                        size_t nc = cap * 2u;
                        while (nc < len + frames) nc *= 2u;
                        float *nm = realloc(mono, nc * sizeof(float));
                        if (!nm) {
                            IMFMediaBuffer_Unlock(mb);
                            IMFMediaBuffer_Release(mb);
                            IMFSample_Release(sample);
                            rc = PLAT_MEDIA_NOMEM;
                            goto cleanup;
                        }
                        mono = nm;
                        cap = nc;
                    }
                    const int16_t *s16 = (const int16_t *)ptr;
                    for (size_t f = 0; f < frames; f++) {
                        int32_t sum = 0;
                        for (UINT32 c = 0; c < ch; c++) sum += s16[f * ch + c];
                        mono[len++] = (float)sum * inv;
                    }
                    IMFMediaBuffer_Unlock(mb);
                }
                IMFMediaBuffer_Release(mb);
            }
            IMFSample_Release(sample);
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    if (len == 0) {
        rc = PLAT_MEDIA_UNSUPPORTED;
        goto cleanup;
    }
    rc = plat_media_resample_linear(mono, len, (int)rate, 16000, out_pcm, out_frames);

cleanup:
    free(mono);
    if (cur_mt) IMFMediaType_Release(cur_mt);
    if (req_mt) IMFMediaType_Release(req_mt);
    if (reader) IMFSourceReader_Release(reader);
    com_leave(entered);
    return rc;
}
