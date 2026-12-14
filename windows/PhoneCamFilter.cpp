#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <dshow.h>
#include <olectl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "phonecam_shm.h"

/* {7A4E9B21-6C3D-4F18-9A55-2B7E8F41C001} */
static const GUID PCAM_CLSID_Filter = {
    0x7a4e9b21, 0x6c3d, 0x4f18, {0x9a, 0x55, 0x2b, 0x7e, 0x8f, 0x41, 0xc0, 0x01}
};
static const wchar_t *PCAM_CLSID_STR = L"{7A4E9B21-6C3D-4F18-9A55-2B7E8F41C001}";
static const wchar_t *PCAM_FRIENDLY_NAME = L"PhoneCam";

static const GUID PCAM_CLSID_VideoInputDeviceCategory = {
    0x860bb310, 0x5d01, 0x11d0, {0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}
};
static const GUID PCAM_CLSID_FilterMapper2 = {
    0xcda42200, 0xbd88, 0x11d0, {0xbd, 0x4e, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}
};
static const GUID PCAM_CLSID_MemoryAllocator = {
    0x1e651cc0, 0xb199, 0x11d0, {0x82, 0x12, 0x00, 0xc0, 0x4f, 0xc3, 0x2c, 0x45}
};
static const GUID PCAM_MEDIATYPE_Video = {
    0x73646976, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static const GUID PCAM_FORMAT_VideoInfo = {
    0x05589f80, 0xc356, 0x11ce, {0xbf, 0x01, 0x00, 0xaa, 0x00, 0x55, 0x59, 0x5a}
};
static const GUID PCAM_MEDIASUBTYPE_I420 = {
    0x30323449, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static const GUID PCAM_MEDIASUBTYPE_IYUV = {
    0x56555949, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static const GUID PCAM_MEDIASUBTYPE_NV12 = {
    0x3231564e, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static const GUID PCAM_MEDIASUBTYPE_YUY2 = {
    0x32595559, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static const GUID PCAM_MEDIASUBTYPE_RGB24 = {
    0xe436eb7d, 0x524f, 0x11ce, {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70}
};
static const GUID PCAM_AMPROPSETID_Pin = {
    0x9b00f101, 0x1567, 0x11d1, {0xb3, 0xf1, 0x00, 0xaa, 0x00, 0x37, 0x61, 0xc5}
};
static const GUID PCAM_PIN_CATEGORY_CAPTURE = {
    0xfb6c4281, 0x0353, 0x11d1, {0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba}
};

#ifndef VFW_S_CANT_CUE
#define VFW_S_CANT_CUE ((HRESULT)0x00040268L)
#endif
#ifndef VFW_E_NOT_STOPPED
#define VFW_E_NOT_STOPPED ((HRESULT)0x80040224L)
#endif
#ifndef VFW_E_ALREADY_CONNECTED
#define VFW_E_ALREADY_CONNECTED ((HRESULT)0x80040204L)
#endif
#ifndef VFW_E_NOT_CONNECTED
#define VFW_E_NOT_CONNECTED ((HRESULT)0x80040209L)
#endif
#ifndef VFW_E_TYPE_NOT_ACCEPTED
#define VFW_E_TYPE_NOT_ACCEPTED ((HRESULT)0x8004022AL)
#endif
#ifndef VFW_E_NO_ACCEPTABLE_TYPES
#define VFW_E_NO_ACCEPTABLE_TYPES ((HRESULT)0x80040207L)
#endif
#ifndef VFW_E_INVALID_DIRECTION
#define VFW_E_INVALID_DIRECTION ((HRESULT)0x80040208L)
#endif
#ifndef VFW_E_NOT_FOUND
#define VFW_E_NOT_FOUND ((HRESULT)0x80040216L)
#endif
#ifndef E_PROP_SET_UNSUPPORTED
#define E_PROP_SET_UNSUPPORTED ((HRESULT)0x80070492L)
#endif
#ifndef E_PROP_ID_UNSUPPORTED
#define E_PROP_ID_UNSUPPORTED ((HRESULT)0x80070490L)
#endif
#ifndef KSPROPERTY_SUPPORT_GET
#define KSPROPERTY_SUPPORT_GET 1
#endif
#define PCAM_AMPROPERTY_PIN_CATEGORY 0

static void CopyWStr(wchar_t *dst, size_t cap, const wchar_t *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = L'\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < cap && src[i] != L'\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = L'\0';
}

static HINSTANCE g_hInst = NULL;
static volatile LONG g_objCount = 0;
static volatile LONG g_lockCount = 0;

static void CopyMediaType(AM_MEDIA_TYPE *dst, const AM_MEDIA_TYPE *src) {
    *dst = *src;
    if (src->cbFormat > 0 && src->pbFormat != NULL) {
        dst->pbFormat = (BYTE *)CoTaskMemAlloc(src->cbFormat);
        if (dst->pbFormat) {
            memcpy(dst->pbFormat, src->pbFormat, src->cbFormat);
        } else {
            dst->cbFormat = 0;
        }
    } else {
        dst->pbFormat = NULL;
        dst->cbFormat = 0;
    }
    if (dst->pUnk) {
        dst->pUnk->AddRef();
    }
}

static void FreeMediaType(AM_MEDIA_TYPE *mt) {
    if (!mt) return;
    if (mt->cbFormat != 0 && mt->pbFormat != NULL) {
        CoTaskMemFree(mt->pbFormat);
        mt->pbFormat = NULL;
        mt->cbFormat = 0;
    }
    if (mt->pUnk) {
        mt->pUnk->Release();
        mt->pUnk = NULL;
    }
}

static AM_MEDIA_TYPE *AllocMediaTypeCopy(const AM_MEDIA_TYPE *src) {
    AM_MEDIA_TYPE *mt = (AM_MEDIA_TYPE *)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
    if (!mt) return NULL;
    CopyMediaType(mt, src);
    return mt;
}

static void DeleteMediaType(AM_MEDIA_TYPE *mt) {
    if (!mt) return;
    FreeMediaType(mt);
    CoTaskMemFree(mt);
}

static int SubtypeIndex(const GUID &sub) {
    if (IsEqualGUID(sub, PCAM_MEDIASUBTYPE_I420)) return 0;
    if (IsEqualGUID(sub, PCAM_MEDIASUBTYPE_IYUV)) return 1;
    if (IsEqualGUID(sub, PCAM_MEDIASUBTYPE_NV12)) return 2;
    if (IsEqualGUID(sub, PCAM_MEDIASUBTYPE_YUY2)) return 3;
    if (IsEqualGUID(sub, PCAM_MEDIASUBTYPE_RGB24)) return 4;
    return -1;
}

static const GUID *IndexToSubtype(int idx) {
    switch (idx) {
        case 0: return &PCAM_MEDIASUBTYPE_I420;
        case 1: return &PCAM_MEDIASUBTYPE_IYUV;
        case 2: return &PCAM_MEDIASUBTYPE_NV12;
        case 3: return &PCAM_MEDIASUBTYPE_YUY2;
        case 4: return &PCAM_MEDIASUBTYPE_RGB24;
        default: return &PCAM_MEDIASUBTYPE_I420;
    }
}

static DWORD CalcImageBytes(int w, int h, int sub_idx) {
    int abs_h = (h < 0) ? -h : h;
    switch (sub_idx) {
        case 0:
        case 1:
        case 2:
            return (DWORD)((uint64_t)w * (uint64_t)abs_h * 3ULL / 2ULL);
        case 3:
            return (DWORD)((uint64_t)w * (uint64_t)abs_h * 2ULL);
        case 4: {
            DWORD stride = (DWORD)(((w * 3) + 3) & ~3);
            return stride * (DWORD)abs_h;
        }
        default:
            return 0;
    }
}

static HRESULT InitVideoMediaType(AM_MEDIA_TYPE *mt, int w, int h, int fps, int sub_idx) {
    memset(mt, 0, sizeof(*mt));
    VIDEOINFOHEADER *vih = (VIDEOINFOHEADER *)CoTaskMemAlloc(sizeof(VIDEOINFOHEADER));
    if (!vih) return E_OUTOFMEMORY;
    memset(vih, 0, sizeof(*vih));

    DWORD bytes = CalcImageBytes(w, h, sub_idx);
    if (fps <= 0) fps = 30;

    vih->rcSource.left = 0;
    vih->rcSource.top = 0;
    vih->rcSource.right = w;
    vih->rcSource.bottom = h;
    vih->rcTarget = vih->rcSource;
    vih->AvgTimePerFrame = 10000000LL / (LONGLONG)fps;
    vih->dwBitRate = (DWORD)((uint64_t)bytes * 8ULL * (uint64_t)fps);

    vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vih->bmiHeader.biWidth = w;
    vih->bmiHeader.biHeight = h;
    vih->bmiHeader.biPlanes = 1;
    vih->bmiHeader.biSizeImage = bytes;

    switch (sub_idx) {
        case 0:
            vih->bmiHeader.biBitCount = 12;
            vih->bmiHeader.biCompression = MAKEFOURCC('I', '4', '2', '0');
            break;
        case 1:
            vih->bmiHeader.biBitCount = 12;
            vih->bmiHeader.biCompression = MAKEFOURCC('I', 'Y', 'U', 'V');
            break;
        case 2:
            vih->bmiHeader.biBitCount = 12;
            vih->bmiHeader.biCompression = MAKEFOURCC('N', 'V', '1', '2');
            break;
        case 3:
            vih->bmiHeader.biBitCount = 16;
            vih->bmiHeader.biCompression = MAKEFOURCC('Y', 'U', 'Y', '2');
            break;
        case 4:
        default:
            vih->bmiHeader.biBitCount = 24;
            vih->bmiHeader.biCompression = BI_RGB;
            break;
    }

    mt->majortype = PCAM_MEDIATYPE_Video;
    mt->subtype = *IndexToSubtype(sub_idx);
    mt->bFixedSizeSamples = TRUE;
    mt->bTemporalCompression = FALSE;
    mt->lSampleSize = (ULONG)bytes;
    mt->formattype = PCAM_FORMAT_VideoInfo;
    mt->pUnk = NULL;
    mt->cbFormat = sizeof(VIDEOINFOHEADER);
    mt->pbFormat = (BYTE *)vih;
    return S_OK;
}

static bool IsSupportedMediaType(const AM_MEDIA_TYPE *mt) {
    if (!mt) return false;
    if (!IsEqualGUID(mt->majortype, PCAM_MEDIATYPE_Video)) return false;
    if (!IsEqualGUID(mt->formattype, PCAM_FORMAT_VideoInfo)) return false;
    if (!mt->pbFormat || mt->cbFormat < sizeof(VIDEOINFOHEADER)) return false;

    int sub_idx = SubtypeIndex(mt->subtype);
    if (sub_idx < 0) return false;

    const VIDEOINFOHEADER *vih = (const VIDEOINFOHEADER *)mt->pbFormat;
    int w = vih->bmiHeader.biWidth;
    int h = vih->bmiHeader.biHeight;
    int abs_h = (h < 0) ? -h : h;
    if (w < 160 || w > (int)PHONECAM_MAX_W || (w & 1) != 0) return false;
    if (abs_h < 120 || abs_h > (int)PHONECAM_MAX_H || (abs_h & 1) != 0) return false;
    if (h < 0 && sub_idx != 4) return false;
    return true;
}

static void FillBlackI420(uint8_t *dst, int w, int h) {
    size_t y_bytes = (size_t)w * (size_t)h;
    size_t uv_bytes = y_bytes / 4;
    memset(dst, 16, y_bytes);
    memset(dst + y_bytes, 128, uv_bytes * 2);
}

static void ScalePlaneBilinear(const uint8_t *src, int src_w, int src_h, int src_stride,
                               uint8_t *dst, int dst_w, int dst_h, int dst_stride) {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
    if (src_w == dst_w && src_h == dst_h) {
        for (int y = 0; y < dst_h; y++) {
            memcpy(dst + (size_t)y * (size_t)dst_stride,
                   src + (size_t)y * (size_t)src_stride,
                   (size_t)dst_w);
        }
        return;
    }

    uint32_t step_x = (dst_w > 1) ? (uint32_t)(((uint64_t)(src_w - 1) << 16) / (uint64_t)(dst_w - 1)) : 0;
    uint32_t step_y = (dst_h > 1) ? (uint32_t)(((uint64_t)(src_h - 1) << 16) / (uint64_t)(dst_h - 1)) : 0;

    for (int y = 0; y < dst_h; y++) {
        uint32_t sy_fp = (uint32_t)y * step_y;
        int sy0 = (int)(sy_fp >> 16);
        int sy1 = (sy0 + 1 < src_h) ? sy0 + 1 : sy0;
        uint32_t fy = (sy_fp & 0xFFFFu) >> 8;
        uint32_t ify = 256u - fy;

        const uint8_t *row0 = src + (size_t)sy0 * (size_t)src_stride;
        const uint8_t *row1 = src + (size_t)sy1 * (size_t)src_stride;
        uint8_t *drow = dst + (size_t)y * (size_t)dst_stride;

        uint32_t sx_fp = 0;
        for (int x = 0; x < dst_w; x++) {
            int sx0 = (int)(sx_fp >> 16);
            int sx1 = (sx0 + 1 < src_w) ? sx0 + 1 : sx0;
            uint32_t fx = (sx_fp & 0xFFFFu) >> 8;
            uint32_t ifx = 256u - fx;

            uint32_t p00 = row0[sx0];
            uint32_t p01 = row0[sx1];
            uint32_t p10 = row1[sx0];
            uint32_t p11 = row1[sx1];

            uint32_t top = p00 * ifx + p01 * fx;
            uint32_t bot = p10 * ifx + p11 * fx;
            drow[x] = (uint8_t)((top * ify + bot * fy + 32768u) >> 16);

            sx_fp += step_x;
        }
    }
}

static void ScaleLetterboxI420(const uint8_t *src, int src_w, int src_h,
                               uint8_t *dst, int dst_w, int dst_h) {
    if (src_w == dst_w && src_h == dst_h) {
        memcpy(dst, src, (size_t)dst_w * (size_t)dst_h * 3u / 2u);
        return;
    }

    int target_w = dst_w;
    int target_h = (int)((int64_t)dst_w * (int64_t)src_h / (int64_t)src_w);
    if (target_h > dst_h) {
        target_h = dst_h;
        target_w = (int)((int64_t)dst_h * (int64_t)src_w / (int64_t)src_h);
    }
    target_w &= ~1;
    target_h &= ~1;
    if (target_w < 2) target_w = 2;
    if (target_h < 2) target_h = 2;

    int off_x = ((dst_w - target_w) / 2) & ~1;
    int off_y = ((dst_h - target_h) / 2) & ~1;

    if (off_x > 0 || off_y > 0 || target_w < dst_w || target_h < dst_h) {
        FillBlackI420(dst, dst_w, dst_h);
    }

    const uint8_t *src_y = src;
    const uint8_t *src_u = src_y + (size_t)src_w * (size_t)src_h;
    const uint8_t *src_v = src_u + ((size_t)src_w / 2u) * ((size_t)src_h / 2u);

    uint8_t *dst_y = dst;
    uint8_t *dst_u = dst_y + (size_t)dst_w * (size_t)dst_h;
    uint8_t *dst_v = dst_u + ((size_t)dst_w / 2u) * ((size_t)dst_h / 2u);

    ScalePlaneBilinear(src_y, src_w, src_h, src_w,
                       dst_y + (size_t)off_y * (size_t)dst_w + (size_t)off_x,
                       target_w, target_h, dst_w);

    ScalePlaneBilinear(src_u, src_w / 2, src_h / 2, src_w / 2,
                       dst_u + (size_t)(off_y / 2) * (size_t)(dst_w / 2) + (size_t)(off_x / 2),
                       target_w / 2, target_h / 2, dst_w / 2);

    ScalePlaneBilinear(src_v, src_w / 2, src_h / 2, src_w / 2,
                       dst_v + (size_t)(off_y / 2) * (size_t)(dst_w / 2) + (size_t)(off_x / 2),
                       target_w / 2, target_h / 2, dst_w / 2);
}

static inline uint8_t ClampU8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static void ConvertI420ToOutput(const uint8_t *i420, int w, int h, int sub_idx,
                                bool top_down_rgb, uint8_t *out) {
    size_t y_size = (size_t)w * (size_t)h;
    size_t uv_size = y_size / 4u;
    const uint8_t *py = i420;
    const uint8_t *pu = i420 + y_size;
    const uint8_t *pv = pu + uv_size;

    if (sub_idx == 0 || sub_idx == 1) {
        memcpy(out, i420, y_size + uv_size * 2u);
        return;
    }

    if (sub_idx == 2) { /* NV12 */
        memcpy(out, py, y_size);
        uint8_t *puv = out + y_size;
        for (size_t i = 0; i < uv_size; i++) {
            puv[i * 2u] = pu[i];
            puv[i * 2u + 1u] = pv[i];
        }
        return;
    }

    if (sub_idx == 3) { /* YUY2 */
        int half_w = w / 2;
        for (int y = 0; y < h; y++) {
            const uint8_t *ry = py + (size_t)y * (size_t)w;
            const uint8_t *ru = pu + (size_t)(y / 2) * (size_t)half_w;
            const uint8_t *rv = pv + (size_t)(y / 2) * (size_t)half_w;
            uint8_t *d = out + (size_t)y * (size_t)w * 2u;
            for (int x = 0; x < half_w; x++) {
                d[x * 4 + 0] = ry[x * 2 + 0];
                d[x * 4 + 1] = ru[x];
                d[x * 4 + 2] = ry[x * 2 + 1];
                d[x * 4 + 3] = rv[x];
            }
        }
        return;
    }

    /* RGB24 (DirectShow uses BGR byte order, bottom-up when biHeight > 0) */
    int half_w = w / 2;
    size_t dst_stride = (size_t)(((w * 3) + 3) & ~3);
    for (int y = 0; y < h; y++) {
        int dst_y = top_down_rgb ? y : (h - 1 - y);
        const uint8_t *ry = py + (size_t)y * (size_t)w;
        const uint8_t *ru = pu + (size_t)(y / 2) * (size_t)half_w;
        const uint8_t *rv = pv + (size_t)(y / 2) * (size_t)half_w;
        uint8_t *d = out + (size_t)dst_y * dst_stride;

        for (int x = 0; x < w; x++) {
            int c = (int)ry[x] - 16;
            int u = (int)ru[x >> 1] - 128;
            int v = (int)rv[x >> 1] - 128;
            int c298 = 298 * c + 128;
            int r = (c298 + 459 * v) >> 8;
            int g = (c298 - 55 * u - 136 * v) >> 8;
            int b = (c298 + 541 * u) >> 8;
            d[x * 3 + 0] = ClampU8(b);
            d[x * 3 + 1] = ClampU8(g);
            d[x * 3 + 2] = ClampU8(r);
        }
    }
}

class ShmReader {
public:
    ShmReader() : hMap_(NULL), hEvent_(NULL), hdr_(NULL), lastOpenTryTick_(0) {}

    ~ShmReader() { Close(); }

    void Close() {
        if (hdr_) {
            UnmapViewOfFile(hdr_);
            hdr_ = NULL;
        }
        if (hMap_) {
            CloseHandle(hMap_);
            hMap_ = NULL;
        }
        if (hEvent_) {
            CloseHandle(hEvent_);
            hEvent_ = NULL;
        }
    }

    bool EnsureOpen(bool force_now) {
        if (hdr_) {
            if (hdr_->magic != PHONECAM_SHM_MAGIC || hdr_->version != PHONECAM_SHM_VERSION ||
                InterlockedCompareExchange(&hdr_->receiver_alive, 0, 0) == 0) {
                Close();
            } else {
                return true;
            }
        }

        ULONGLONG now = GetTickCount64();
        if (!force_now && (now - lastOpenTryTick_) < 200) {
            return false;
        }
        lastOpenTryTick_ = now;

        HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, PHONECAM_SHM_NAME);
        if (!hMap) return false;

        PhoneCamShmHeader *hdr = (PhoneCamShmHeader *)MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
        if (!hdr || hdr->magic != PHONECAM_SHM_MAGIC || hdr->version != PHONECAM_SHM_VERSION ||
            InterlockedCompareExchange(&hdr->receiver_alive, 0, 0) == 0) {
            if (hdr) UnmapViewOfFile(hdr);
            CloseHandle(hMap);
            return false;
        }

        hMap_ = hMap;
        hdr_ = hdr;
        hEvent_ = OpenEventW(SYNCHRONIZE, FALSE, PHONECAM_EVENT_NAME);
        return true;
    }

    void QueryLiveResolution(int *w_out, int *h_out, int *fps_out) {
        *w_out = 1920;
        *h_out = 1080;
        *fps_out = 30;
        if (!EnsureOpen(true)) return;
        uint32_t w = hdr_->width;
        uint32_t h = hdr_->height;
        uint32_t fps_n = hdr_->fps_num;
        uint32_t fps_d = hdr_->fps_den ? hdr_->fps_den : 1u;
        if (w >= 160 && w <= PHONECAM_MAX_W && (w & 1u) == 0 &&
            h >= 120 && h <= PHONECAM_MAX_H && (h & 1u) == 0) {
            *w_out = (int)w;
            *h_out = (int)h;
        }
        if (fps_n > 0 && fps_n / fps_d >= 5 && fps_n / fps_d <= 120) {
            *fps_out = (int)(fps_n / fps_d);
        }
    }

    HANDLE EventHandle() const { return hEvent_; }

    enum ReadResult { ReadError = 0, ReadNew = 1, ReadUnchanged = 2 };

    /* Copies latest I420 frame into scratch_buf if valid and newer than skip_fid. */
    ReadResult ReadLatestFrame(uint8_t *scratch_buf, size_t scratch_cap,
                               uint64_t skip_fid,
                               int *out_w, int *out_h, uint64_t *out_frame_id) {
        if (!EnsureOpen(false)) return ReadError;

        for (int attempt = 0; attempt < 4; attempt++) {
            LONG slot = hdr_->active_slot & 1;
            LONG g1 = hdr_->slot_gen[slot];
            phonecam_memory_barrier();
            if (g1 & 1) {
                SwitchToThread();
                continue;
            }
            uint32_t w = hdr_->width;
            uint32_t h = hdr_->height;
            uint64_t fid = hdr_->frame_id;
            if (w < 160 || w > PHONECAM_MAX_W || (w & 1u) != 0 ||
                h < 120 || h > PHONECAM_MAX_H || (h & 1u) != 0 || fid == 0) {
                return ReadError;
            }
            if (skip_fid != 0 && fid == skip_fid) {
                phonecam_memory_barrier();
                if (hdr_->slot_gen[slot] == g1) {
                    *out_w = (int)w;
                    *out_h = (int)h;
                    *out_frame_id = fid;
                    return ReadUnchanged;
                }
                continue;
            }
            size_t bytes = (size_t)w * (size_t)h * 3u / 2u;
            if (bytes > scratch_cap || bytes > hdr_->slot_bytes) {
                return ReadError;
            }
            const uint8_t *src = phonecam_shm_slot(hdr_, (uint32_t)slot);
            memcpy(scratch_buf, src, bytes);
            phonecam_memory_barrier();
            LONG g2 = hdr_->slot_gen[slot];
            if (g1 == g2) {
                *out_w = (int)w;
                *out_h = (int)h;
                *out_frame_id = fid;
                return ReadNew;
            }
        }
        return ReadError;
    }

private:
    HANDLE hMap_;
    HANDLE hEvent_;
    PhoneCamShmHeader *hdr_;
    ULONGLONG lastOpenTryTick_;
};

class PhoneCamFilter;
class PhoneCamPin;

struct ResolutionPreset {
    int w;
    int h;
    int fps;
};

static const ResolutionPreset kDefaultPresets[] = {
    {1920, 1080, 30},
    {1280, 720, 30},
    {3840, 2160, 30},
    {1080, 1920, 30},
    {720, 1280, 30},
    {640, 480, 30},
};
static const int kNumSubtypes = 5;

class PhoneCamEnumMediaTypes : public IEnumMediaTypes {
public:
    PhoneCamEnumMediaTypes(int live_w, int live_h, int live_fps,
                           bool has_live, bool has_pref, const AM_MEDIA_TYPE *pref, ULONG pos = 0)
        : ref_(1), pos_(pos), live_w_(live_w), live_h_(live_h), live_fps_(live_fps),
          has_live_(has_live), has_pref_(has_pref) {
        InterlockedIncrement(&g_objCount);
        memset(&pref_, 0, sizeof(pref_));
        if (has_pref && pref) {
            CopyMediaType(&pref_, pref);
        } else {
            has_pref_ = false;
        }
    }

    ~PhoneCamEnumMediaTypes() {
        FreeMediaType(&pref_);
        InterlockedDecrement(&g_objCount);
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IEnumMediaTypes)) {
            *ppv = static_cast<IEnumMediaTypes *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = (ULONG)InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }

    ULONG TotalCount() const {
        ULONG presets = (ULONG)(sizeof(kDefaultPresets) / sizeof(kDefaultPresets[0])) * kNumSubtypes;
        ULONG extra = 0;
        if (has_pref_) extra += 1;
        if (has_live_) extra += kNumSubtypes;
        return extra + presets;
    }

    HRESULT BuildAt(ULONG idx, AM_MEDIA_TYPE **ppmt) const {
        if (has_pref_) {
            if (idx == 0) {
                *ppmt = AllocMediaTypeCopy(&pref_);
                return *ppmt ? S_OK : E_OUTOFMEMORY;
            }
            idx--;
        }
        if (has_live_) {
            if (idx < (ULONG)kNumSubtypes) {
                AM_MEDIA_TYPE *mt = (AM_MEDIA_TYPE *)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
                if (!mt) return E_OUTOFMEMORY;
                HRESULT hr = InitVideoMediaType(mt, live_w_, live_h_, live_fps_, (int)idx);
                if (FAILED(hr)) {
                    CoTaskMemFree(mt);
                    return hr;
                }
                *ppmt = mt;
                return S_OK;
            }
            idx -= (ULONG)kNumSubtypes;
        }
        ULONG preset_idx = idx / (ULONG)kNumSubtypes;
        int sub_idx = (int)(idx % (ULONG)kNumSubtypes);
        ULONG num_presets = (ULONG)(sizeof(kDefaultPresets) / sizeof(kDefaultPresets[0]));
        if (preset_idx >= num_presets) return S_FALSE;

        AM_MEDIA_TYPE *mt = (AM_MEDIA_TYPE *)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
        if (!mt) return E_OUTOFMEMORY;
        HRESULT hr = InitVideoMediaType(mt, kDefaultPresets[preset_idx].w,
                                        kDefaultPresets[preset_idx].h,
                                        kDefaultPresets[preset_idx].fps, sub_idx);
        if (FAILED(hr)) {
            CoTaskMemFree(mt);
            return hr;
        }
        *ppmt = mt;
        return S_OK;
    }

    STDMETHODIMP Next(ULONG cMediaTypes, AM_MEDIA_TYPE **ppMediaTypes, ULONG *pcFetched) override {
        if (!ppMediaTypes) return E_POINTER;
        if (cMediaTypes != 1 && !pcFetched) return E_INVALIDARG;

        ULONG total = TotalCount();
        ULONG fetched = 0;
        while (fetched < cMediaTypes && pos_ < total) {
            HRESULT hr = BuildAt(pos_, &ppMediaTypes[fetched]);
            if (FAILED(hr)) return hr;
            pos_++;
            fetched++;
        }
        if (pcFetched) *pcFetched = fetched;
        return (fetched == cMediaTypes) ? S_OK : S_FALSE;
    }

    STDMETHODIMP Skip(ULONG cMediaTypes) override {
        ULONG total = TotalCount();
        pos_ += cMediaTypes;
        if (pos_ > total) {
            pos_ = total;
            return S_FALSE;
        }
        return S_OK;
    }

    STDMETHODIMP Reset() override {
        pos_ = 0;
        return S_OK;
    }

    STDMETHODIMP Clone(IEnumMediaTypes **ppEnum) override {
        if (!ppEnum) return E_POINTER;
        PhoneCamEnumMediaTypes *e = new PhoneCamEnumMediaTypes(
            live_w_, live_h_, live_fps_, has_live_, has_pref_, has_pref_ ? &pref_ : NULL, pos_);
        *ppEnum = e;
        return S_OK;
    }

private:
    volatile LONG ref_;
    ULONG pos_;
    int live_w_, live_h_, live_fps_;
    bool has_live_;
    bool has_pref_;
    AM_MEDIA_TYPE pref_;
};

class PhoneCamPin
    : public IPin
    , public IAMStreamConfig
    , public IKsPropertySet
    , public IQualityControl {
public:
    PhoneCamPin(PhoneCamFilter *filter, CRITICAL_SECTION *cs);
    ~PhoneCamPin();

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* IPin */
    STDMETHODIMP Connect(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP ReceiveConnection(IPin *pConnector, const AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP Disconnect() override;
    STDMETHODIMP ConnectedTo(IPin **pPin) override;
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP QueryPinInfo(PIN_INFO *pInfo) override;
    STDMETHODIMP QueryDirection(PIN_DIRECTION *pPinDir) override;
    STDMETHODIMP QueryId(LPWSTR *Id) override;
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes **ppEnum) override;
    STDMETHODIMP QueryInternalConnections(IPin **apPin, ULONG *nPin) override;
    STDMETHODIMP EndOfStream() override;
    STDMETHODIMP BeginFlush() override;
    STDMETHODIMP EndFlush() override;
    STDMETHODIMP NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate) override;

    /* IAMStreamConfig */
    STDMETHODIMP SetFormat(AM_MEDIA_TYPE *pmt) override;
    STDMETHODIMP GetFormat(AM_MEDIA_TYPE **ppmt) override;
    STDMETHODIMP GetNumberOfCapabilities(int *piCount, int *piSize) override;
    STDMETHODIMP GetStreamCaps(int iIndex, AM_MEDIA_TYPE **ppmt, BYTE *pSCC) override;

    /* IKsPropertySet */
    STDMETHODIMP Set(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                     DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData) override;
    STDMETHODIMP Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                     DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                     DWORD *pcbReturned) override;
    STDMETHODIMP QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD *pTypeSupport) override;

    /* IQualityControl */
    STDMETHODIMP Notify(IBaseFilter *pSelf, Quality q) override;
    STDMETHODIMP SetSink(IQualityControl *piqc) override;

    /* Filter control helpers */
    HRESULT Active();
    HRESULT Inactive();
    void Run();
    void Pause();

private:
    HRESULT NegotiateConnection(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt);
    static DWORD WINAPI ThreadProc(LPVOID param);
    void StreamLoop();

    PhoneCamFilter *filter_;
    CRITICAL_SECTION *cs_;
    IPin *connected_pin_;
    IMemInputPin *input_pin_;
    IMemAllocator *allocator_;
    AM_MEDIA_TYPE mt_;
    bool has_mt_;
    AM_MEDIA_TYPE pref_mt_;
    bool has_pref_;

    HANDLE thread_;
    HANDLE stop_event_;
    HANDLE run_event_;
    volatile LONG running_flag_;
    ShmReader shm_;
};

class PhoneCamEnumPins : public IEnumPins {
public:
    PhoneCamEnumPins(IPin *pin, ULONG pos = 0) : ref_(1), pin_(pin), pos_(pos) {
        InterlockedIncrement(&g_objCount);
        if (pin_) pin_->AddRef();
    }
    ~PhoneCamEnumPins() {
        if (pin_) pin_->Release();
        InterlockedDecrement(&g_objCount);
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IEnumPins)) {
            *ppv = static_cast<IEnumPins *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = (ULONG)InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }

    STDMETHODIMP Next(ULONG cPins, IPin **ppPins, ULONG *pcFetched) override {
        if (!ppPins) return E_POINTER;
        if (cPins != 1 && !pcFetched) return E_INVALIDARG;
        ULONG fetched = 0;
        if (cPins > 0 && pos_ == 0 && pin_) {
            ppPins[0] = pin_;
            pin_->AddRef();
            pos_ = 1;
            fetched = 1;
        }
        if (pcFetched) *pcFetched = fetched;
        return (fetched == cPins) ? S_OK : S_FALSE;
    }

    STDMETHODIMP Skip(ULONG cPins) override {
        pos_ += cPins;
        if (pos_ > 1) {
            pos_ = 1;
            return S_FALSE;
        }
        return S_OK;
    }

    STDMETHODIMP Reset() override {
        pos_ = 0;
        return S_OK;
    }

    STDMETHODIMP Clone(IEnumPins **ppEnum) override {
        if (!ppEnum) return E_POINTER;
        *ppEnum = new PhoneCamEnumPins(pin_, pos_);
        return S_OK;
    }

private:
    volatile LONG ref_;
    IPin *pin_;
    ULONG pos_;
};

class PhoneCamFilter
    : public IBaseFilter
    , public IAMFilterMiscFlags {
public:
    PhoneCamFilter()
        : ref_(1), state_(State_Stopped), clock_(NULL), graph_(NULL), pin_(NULL) {
        InterlockedIncrement(&g_objCount);
        InitializeCriticalSection(&cs_);
        memset(name_, 0, sizeof(name_));
        CopyWStr(name_, sizeof(name_) / sizeof(name_[0]), PCAM_FRIENDLY_NAME);
        pin_ = new PhoneCamPin(this, &cs_);
    }

    ~PhoneCamFilter() {
        if (pin_) {
            pin_->Inactive();
            pin_->Disconnect();
            delete pin_;
            pin_ = NULL;
        }
        if (clock_) {
            clock_->Release();
            clock_ = NULL;
        }
        DeleteCriticalSection(&cs_);
        InterlockedDecrement(&g_objCount);
    }

    FILTER_STATE CurrentState() const { return state_; }

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) ||
            IsEqualGUID(riid, IID_IPersist) ||
            IsEqualGUID(riid, IID_IMediaFilter) ||
            IsEqualGUID(riid, IID_IBaseFilter)) {
            *ppv = static_cast<IBaseFilter *>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualGUID(riid, IID_IAMFilterMiscFlags)) {
            *ppv = static_cast<IAMFilterMiscFlags *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = (ULONG)InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }

    /* IPersist */
    STDMETHODIMP GetClassID(CLSID *pClassID) override {
        if (!pClassID) return E_POINTER;
        *pClassID = PCAM_CLSID_Filter;
        return S_OK;
    }

    /* IMediaFilter */
    STDMETHODIMP Stop() override {
        EnterCriticalSection(&cs_);
        if (state_ != State_Stopped) {
            state_ = State_Stopped;
            LeaveCriticalSection(&cs_);
            pin_->Inactive();
            return S_OK;
        }
        LeaveCriticalSection(&cs_);
        return S_OK;
    }

    STDMETHODIMP Pause() override {
        EnterCriticalSection(&cs_);
        FILTER_STATE prev = state_;
        state_ = State_Paused;
        if (prev == State_Stopped) {
            LeaveCriticalSection(&cs_);
            HRESULT hr = pin_->Active();
            if (FAILED(hr)) {
                EnterCriticalSection(&cs_);
                state_ = State_Stopped;
                LeaveCriticalSection(&cs_);
                return hr;
            }
            pin_->Pause();
            return S_OK;
        }
        LeaveCriticalSection(&cs_);
        pin_->Pause();
        return S_OK;
    }

    STDMETHODIMP Run(REFERENCE_TIME tStart) override {
        (void)tStart;
        EnterCriticalSection(&cs_);
        FILTER_STATE prev = state_;
        state_ = State_Running;
        if (prev == State_Stopped) {
            LeaveCriticalSection(&cs_);
            HRESULT hr = pin_->Active();
            if (FAILED(hr)) {
                EnterCriticalSection(&cs_);
                state_ = State_Stopped;
                LeaveCriticalSection(&cs_);
                return hr;
            }
            pin_->Run();
            return S_OK;
        }
        LeaveCriticalSection(&cs_);
        pin_->Run();
        return S_OK;
    }

    STDMETHODIMP GetState(DWORD dwMilliSecsTimeout, FILTER_STATE *State) override {
        (void)dwMilliSecsTimeout;
        if (!State) return E_POINTER;
        EnterCriticalSection(&cs_);
        *State = state_;
        FILTER_STATE s = state_;
        LeaveCriticalSection(&cs_);
        return (s == State_Paused) ? VFW_S_CANT_CUE : S_OK;
    }

    STDMETHODIMP SetSyncSource(IReferenceClock *pClock) override {
        EnterCriticalSection(&cs_);
        if (clock_) clock_->Release();
        clock_ = pClock;
        if (clock_) clock_->AddRef();
        LeaveCriticalSection(&cs_);
        return S_OK;
    }

    STDMETHODIMP GetSyncSource(IReferenceClock **pClock) override {
        if (!pClock) return E_POINTER;
        EnterCriticalSection(&cs_);
        *pClock = clock_;
        if (clock_) clock_->AddRef();
        LeaveCriticalSection(&cs_);
        return S_OK;
    }

    /* IBaseFilter */
    STDMETHODIMP EnumPins(IEnumPins **ppEnum) override {
        if (!ppEnum) return E_POINTER;
        *ppEnum = new PhoneCamEnumPins(static_cast<IPin *>(pin_));
        return S_OK;
    }

    STDMETHODIMP FindPin(LPCWSTR Id, IPin **ppPin) override {
        if (!ppPin) return E_POINTER;
        *ppPin = NULL;
        if (!Id) return E_POINTER;
        if (wcscmp(Id, L"Capture") == 0) {
            *ppPin = static_cast<IPin *>(pin_);
            (*ppPin)->AddRef();
            return S_OK;
        }
        return VFW_E_NOT_FOUND;
    }

    STDMETHODIMP QueryFilterInfo(FILTER_INFO *pInfo) override {
        if (!pInfo) return E_POINTER;
        EnterCriticalSection(&cs_);
        CopyWStr(pInfo->achName, MAX_FILTER_NAME, name_);
        pInfo->pGraph = graph_;
        if (graph_) graph_->AddRef();
        LeaveCriticalSection(&cs_);
        return S_OK;
    }

    STDMETHODIMP JoinFilterGraph(IFilterGraph *pGraph, LPCWSTR pName) override {
        EnterCriticalSection(&cs_);
        graph_ = pGraph; /* Weak reference per DirectShow contract */
        if (pName && pName[0]) {
            CopyWStr(name_, MAX_FILTER_NAME, pName);
        } else {
            CopyWStr(name_, MAX_FILTER_NAME, PCAM_FRIENDLY_NAME);
        }
        LeaveCriticalSection(&cs_);
        return S_OK;
    }

    STDMETHODIMP QueryVendorInfo(LPWSTR *pVendorInfo) override {
        (void)pVendorInfo;
        return E_NOTIMPL;
    }

    /* IAMFilterMiscFlags */
    STDMETHODIMP_(ULONG) GetMiscFlags() override {
        return AM_FILTER_MISC_FLAGS_IS_SOURCE;
    }

private:
    volatile LONG ref_;
    CRITICAL_SECTION cs_;
    FILTER_STATE state_;
    IReferenceClock *clock_;
    IFilterGraph *graph_;
    WCHAR name_[MAX_FILTER_NAME];
    PhoneCamPin *pin_;
};

/* ---------------- PhoneCamPin implementation ---------------- */

PhoneCamPin::PhoneCamPin(PhoneCamFilter *filter, CRITICAL_SECTION *cs)
    : filter_(filter), cs_(cs), connected_pin_(NULL), input_pin_(NULL),
      allocator_(NULL), has_mt_(false), has_pref_(false),
      thread_(NULL), stop_event_(NULL), run_event_(NULL), running_flag_(0) {
    memset(&mt_, 0, sizeof(mt_));
    memset(&pref_mt_, 0, sizeof(pref_mt_));
    InitVideoMediaType(&pref_mt_, 1920, 1080, 30, 0);
}

PhoneCamPin::~PhoneCamPin() {
    Inactive();
    if (connected_pin_) connected_pin_->Release();
    if (input_pin_) input_pin_->Release();
    if (allocator_) allocator_->Release();
    FreeMediaType(&mt_);
    FreeMediaType(&pref_mt_);
}

STDMETHODIMP PhoneCamPin::QueryInterface(REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IPin)) {
        *ppv = static_cast<IPin *>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualGUID(riid, IID_IAMStreamConfig)) {
        *ppv = static_cast<IAMStreamConfig *>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualGUID(riid, IID_IKsPropertySet)) {
        *ppv = static_cast<IKsPropertySet *>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualGUID(riid, IID_IQualityControl)) {
        *ppv = static_cast<IQualityControl *>(this);
        AddRef();
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) PhoneCamPin::AddRef() { return filter_->AddRef(); }
STDMETHODIMP_(ULONG) PhoneCamPin::Release() { return filter_->Release(); }

HRESULT PhoneCamPin::NegotiateConnection(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt) {
    HRESULT hr = pReceivePin->QueryInterface(IID_IMemInputPin, (void **)&input_pin_);
    if (FAILED(hr)) return hr;

    hr = pReceivePin->ReceiveConnection(static_cast<IPin *>(this), pmt);
    if (FAILED(hr)) {
        input_pin_->Release();
        input_pin_ = NULL;
        return hr;
    }

    IMemAllocator *alloc = NULL;
    if (FAILED(input_pin_->GetAllocator(&alloc)) || !alloc) {
        hr = CoCreateInstance(PCAM_CLSID_MemoryAllocator, NULL, CLSCTX_INPROC_SERVER,
                              IID_IMemAllocator, (void **)&alloc);
        if (FAILED(hr) || !alloc) {
            pReceivePin->Disconnect();
            input_pin_->Release();
            input_pin_ = NULL;
            return FAILED(hr) ? hr : E_FAIL;
        }
    }

    const VIDEOINFOHEADER *vih = (const VIDEOINFOHEADER *)pmt->pbFormat;
    ALLOCATOR_PROPERTIES req, actual;
    memset(&req, 0, sizeof(req));
    memset(&actual, 0, sizeof(actual));
    req.cBuffers = 3;
    req.cbBuffer = (long)vih->bmiHeader.biSizeImage;
    if (req.cbBuffer < 1) req.cbBuffer = (long)pmt->lSampleSize;
    req.cbAlign = 1;
    req.cbPrefix = 0;

    hr = alloc->SetProperties(&req, &actual);
    if (SUCCEEDED(hr)) {
        hr = input_pin_->NotifyAllocator(alloc, FALSE);
    }
    if (FAILED(hr)) {
        alloc->Release();
        pReceivePin->Disconnect();
        input_pin_->Release();
        input_pin_ = NULL;
        return hr;
    }

    allocator_ = alloc;
    FreeMediaType(&mt_);
    CopyMediaType(&mt_, pmt);
    has_mt_ = true;
    connected_pin_ = pReceivePin;
    connected_pin_->AddRef();
    return S_OK;
}

STDMETHODIMP PhoneCamPin::Connect(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt) {
    if (!pReceivePin) return E_POINTER;

    EnterCriticalSection(cs_);
    if (connected_pin_) {
        LeaveCriticalSection(cs_);
        return VFW_E_ALREADY_CONNECTED;
    }
    if (filter_->CurrentState() != State_Stopped) {
        LeaveCriticalSection(cs_);
        return VFW_E_NOT_STOPPED;
    }

    PIN_DIRECTION dir = PINDIR_OUTPUT;
    if (FAILED(pReceivePin->QueryDirection(&dir)) || dir != PINDIR_INPUT) {
        LeaveCriticalSection(cs_);
        return VFW_E_INVALID_DIRECTION;
    }

    if (pmt) {
        if (!IsSupportedMediaType(pmt)) {
            LeaveCriticalSection(cs_);
            return VFW_E_TYPE_NOT_ACCEPTED;
        }
        HRESULT hr = NegotiateConnection(pReceivePin, pmt);
        LeaveCriticalSection(cs_);
        return hr;
    }

    int live_w = 1920, live_h = 1080, live_fps = 30;
    shm_.QueryLiveResolution(&live_w, &live_h, &live_fps);
    bool has_live = shm_.EnsureOpen(false);
    PhoneCamEnumMediaTypes enumer(live_w, live_h, live_fps, has_live, has_pref_, &pref_mt_);

    AM_MEDIA_TYPE *cand = NULL;
    ULONG fetched = 0;
    while (enumer.Next(1, &cand, &fetched) == S_OK && fetched == 1) {
        HRESULT hr = NegotiateConnection(pReceivePin, cand);
        DeleteMediaType(cand);
        cand = NULL;
        if (SUCCEEDED(hr)) {
            LeaveCriticalSection(cs_);
            return S_OK;
        }
    }

    LeaveCriticalSection(cs_);
    return VFW_E_NO_ACCEPTABLE_TYPES;
}

STDMETHODIMP PhoneCamPin::ReceiveConnection(IPin *pConnector, const AM_MEDIA_TYPE *pmt) {
    (void)pConnector;
    (void)pmt;
    return E_UNEXPECTED;
}

STDMETHODIMP PhoneCamPin::Disconnect() {
    EnterCriticalSection(cs_);
    if (filter_->CurrentState() != State_Stopped) {
        LeaveCriticalSection(cs_);
        return VFW_E_NOT_STOPPED;
    }
    if (!connected_pin_) {
        LeaveCriticalSection(cs_);
        return S_FALSE;
    }
    if (allocator_) {
        allocator_->Release();
        allocator_ = NULL;
    }
    if (input_pin_) {
        input_pin_->Release();
        input_pin_ = NULL;
    }
    connected_pin_->Release();
    connected_pin_ = NULL;
    FreeMediaType(&mt_);
    has_mt_ = false;
    LeaveCriticalSection(cs_);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::ConnectedTo(IPin **pPin) {
    if (!pPin) return E_POINTER;
    EnterCriticalSection(cs_);
    *pPin = connected_pin_;
    if (connected_pin_) connected_pin_->AddRef();
    LeaveCriticalSection(cs_);
    return connected_pin_ ? S_OK : VFW_E_NOT_CONNECTED;
}

STDMETHODIMP PhoneCamPin::ConnectionMediaType(AM_MEDIA_TYPE *pmt) {
    if (!pmt) return E_POINTER;
    EnterCriticalSection(cs_);
    if (!connected_pin_ || !has_mt_) {
        memset(pmt, 0, sizeof(*pmt));
        LeaveCriticalSection(cs_);
        return VFW_E_NOT_CONNECTED;
    }
    CopyMediaType(pmt, &mt_);
    LeaveCriticalSection(cs_);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::QueryPinInfo(PIN_INFO *pInfo) {
    if (!pInfo) return E_POINTER;
    pInfo->pFilter = static_cast<IBaseFilter *>(filter_);
    pInfo->pFilter->AddRef();
    pInfo->dir = PINDIR_OUTPUT;
    CopyWStr(pInfo->achName, MAX_PIN_NAME, L"Capture");
    return S_OK;
}

STDMETHODIMP PhoneCamPin::QueryDirection(PIN_DIRECTION *pPinDir) {
    if (!pPinDir) return E_POINTER;
    *pPinDir = PINDIR_OUTPUT;
    return S_OK;
}

STDMETHODIMP PhoneCamPin::QueryId(LPWSTR *Id) {
    if (!Id) return E_POINTER;
    size_t bytes = (wcslen(L"Capture") + 1) * sizeof(WCHAR);
    *Id = (LPWSTR)CoTaskMemAlloc(bytes);
    if (!*Id) return E_OUTOFMEMORY;
    memcpy(*Id, L"Capture", bytes);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::QueryAccept(const AM_MEDIA_TYPE *pmt) {
    return IsSupportedMediaType(pmt) ? S_OK : S_FALSE;
}

STDMETHODIMP PhoneCamPin::EnumMediaTypes(IEnumMediaTypes **ppEnum) {
    if (!ppEnum) return E_POINTER;
    EnterCriticalSection(cs_);
    int live_w = 1920, live_h = 1080, live_fps = 30;
    shm_.QueryLiveResolution(&live_w, &live_h, &live_fps);
    bool has_live = shm_.EnsureOpen(false);
    *ppEnum = new PhoneCamEnumMediaTypes(live_w, live_h, live_fps, has_live, has_pref_, &pref_mt_);
    LeaveCriticalSection(cs_);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::QueryInternalConnections(IPin **apPin, ULONG *nPin) {
    (void)apPin;
    (void)nPin;
    return E_NOTIMPL;
}

STDMETHODIMP PhoneCamPin::EndOfStream() { return E_UNEXPECTED; }
STDMETHODIMP PhoneCamPin::BeginFlush() { return E_UNEXPECTED; }
STDMETHODIMP PhoneCamPin::EndFlush() { return E_UNEXPECTED; }
STDMETHODIMP PhoneCamPin::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate) {
    (void)tStart; (void)tStop; (void)dRate;
    return S_OK;
}

STDMETHODIMP PhoneCamPin::SetFormat(AM_MEDIA_TYPE *pmt) {
    if (!pmt) {
        EnterCriticalSection(cs_);
        has_pref_ = false;
        LeaveCriticalSection(cs_);
        return S_OK;
    }
    if (!IsSupportedMediaType(pmt)) return VFW_E_TYPE_NOT_ACCEPTED;

    EnterCriticalSection(cs_);
    if (connected_pin_) {
        const VIDEOINFOHEADER *cur = (const VIDEOINFOHEADER *)mt_.pbFormat;
        const VIDEOINFOHEADER *req = (const VIDEOINFOHEADER *)pmt->pbFormat;
        if (!IsEqualGUID(mt_.subtype, pmt->subtype) ||
            cur->bmiHeader.biWidth != req->bmiHeader.biWidth ||
            cur->bmiHeader.biHeight != req->bmiHeader.biHeight) {
            LeaveCriticalSection(cs_);
            return VFW_E_NOT_STOPPED;
        }
    }
    FreeMediaType(&pref_mt_);
    CopyMediaType(&pref_mt_, pmt);
    has_pref_ = true;
    LeaveCriticalSection(cs_);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::GetFormat(AM_MEDIA_TYPE **ppmt) {
    if (!ppmt) return E_POINTER;
    EnterCriticalSection(cs_);
    if (has_mt_) {
        *ppmt = AllocMediaTypeCopy(&mt_);
        LeaveCriticalSection(cs_);
        return *ppmt ? S_OK : E_OUTOFMEMORY;
    }
    if (has_pref_) {
        *ppmt = AllocMediaTypeCopy(&pref_mt_);
        LeaveCriticalSection(cs_);
        return *ppmt ? S_OK : E_OUTOFMEMORY;
    }
    int live_w = 1920, live_h = 1080, live_fps = 30;
    shm_.QueryLiveResolution(&live_w, &live_h, &live_fps);
    AM_MEDIA_TYPE *mt = (AM_MEDIA_TYPE *)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
    if (!mt) {
        LeaveCriticalSection(cs_);
        return E_OUTOFMEMORY;
    }
    HRESULT hr = InitVideoMediaType(mt, live_w, live_h, live_fps, 0);
    if (FAILED(hr)) {
        CoTaskMemFree(mt);
        LeaveCriticalSection(cs_);
        return hr;
    }
    *ppmt = mt;
    LeaveCriticalSection(cs_);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::GetNumberOfCapabilities(int *piCount, int *piSize) {
    if (!piCount || !piSize) return E_POINTER;
    int num_presets = (int)(sizeof(kDefaultPresets) / sizeof(kDefaultPresets[0]));
    *piCount = (num_presets + 1) * kNumSubtypes; /* +1 slot group for live stream resolution */
    *piSize = (int)sizeof(VIDEO_STREAM_CONFIG_CAPS);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::GetStreamCaps(int iIndex, AM_MEDIA_TYPE **ppmt, BYTE *pSCC) {
    if (!ppmt || !pSCC) return E_POINTER;
    int num_presets = (int)(sizeof(kDefaultPresets) / sizeof(kDefaultPresets[0]));
    int total = (num_presets + 1) * kNumSubtypes;
    if (iIndex < 0 || iIndex >= total) return S_FALSE;

    int group = iIndex / kNumSubtypes;
    int sub_idx = iIndex % kNumSubtypes;
    int w = 1920, h = 1080, fps = 30;

    if (group == 0) {
        shm_.QueryLiveResolution(&w, &h, &fps);
    } else {
        w = kDefaultPresets[group - 1].w;
        h = kDefaultPresets[group - 1].h;
        fps = kDefaultPresets[group - 1].fps;
    }

    AM_MEDIA_TYPE *mt = (AM_MEDIA_TYPE *)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
    if (!mt) return E_OUTOFMEMORY;
    HRESULT hr = InitVideoMediaType(mt, w, h, fps, sub_idx);
    if (FAILED(hr)) {
        CoTaskMemFree(mt);
        return hr;
    }
    *ppmt = mt;

    VIDEO_STREAM_CONFIG_CAPS *scc = (VIDEO_STREAM_CONFIG_CAPS *)pSCC;
    memset(scc, 0, sizeof(*scc));
    scc->guid = PCAM_FORMAT_VideoInfo;
    scc->VideoStandard = AnalogVideo_None;
    scc->InputSize.cx = w;
    scc->InputSize.cy = h;
    scc->MinCroppingSize.cx = w;
    scc->MinCroppingSize.cy = h;
    scc->MaxCroppingSize.cx = w;
    scc->MaxCroppingSize.cy = h;
    scc->CropGranularityX = 1;
    scc->CropGranularityY = 1;
    scc->MinOutputSize.cx = 160;
    scc->MinOutputSize.cy = 120;
    scc->MaxOutputSize.cx = (LONG)PHONECAM_MAX_W;
    scc->MaxOutputSize.cy = (LONG)PHONECAM_MAX_H;
    scc->OutputGranularityX = 2;
    scc->OutputGranularityY = 2;
    scc->MinFrameInterval = 10000000LL / 120LL;
    scc->MaxFrameInterval = 10000000LL / 5LL;
    scc->MinBitsPerSecond = 160 * 120 * 12 * 5;
    scc->MaxBitsPerSecond = (LONG)(PHONECAM_MAX_W * 1000 * 60);
    return S_OK;
}

STDMETHODIMP PhoneCamPin::Set(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                              DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData) {
    (void)guidPropSet; (void)dwPropID; (void)pInstanceData;
    (void)cbInstanceData; (void)pPropData; (void)cbPropData;
    return E_NOTIMPL;
}

STDMETHODIMP PhoneCamPin::Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                              DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                              DWORD *pcbReturned) {
    (void)pInstanceData; (void)cbInstanceData;
    if (!IsEqualGUID(guidPropSet, PCAM_AMPROPSETID_Pin)) return E_PROP_SET_UNSUPPORTED;
    if (dwPropID != PCAM_AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
    if (!pPropData && !pcbReturned) return E_POINTER;
    if (pcbReturned) *pcbReturned = sizeof(GUID);
    if (!pPropData) return S_OK;
    if (cbPropData < sizeof(GUID)) return E_UNEXPECTED;
    *(GUID *)pPropData = PCAM_PIN_CATEGORY_CAPTURE;
    return S_OK;
}

STDMETHODIMP PhoneCamPin::QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD *pTypeSupport) {
    if (!IsEqualGUID(guidPropSet, PCAM_AMPROPSETID_Pin)) return E_PROP_SET_UNSUPPORTED;
    if (dwPropID != PCAM_AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
    if (pTypeSupport) *pTypeSupport = KSPROPERTY_SUPPORT_GET;
    return S_OK;
}

STDMETHODIMP PhoneCamPin::Notify(IBaseFilter *pSelf, Quality q) {
    (void)pSelf; (void)q;
    return S_OK;
}

STDMETHODIMP PhoneCamPin::SetSink(IQualityControl *piqc) {
    (void)piqc;
    return S_OK;
}

HRESULT PhoneCamPin::Active() {
    EnterCriticalSection(cs_);
    if (!connected_pin_ || !allocator_) {
        LeaveCriticalSection(cs_);
        return S_OK;
    }
    if (thread_) {
        LeaveCriticalSection(cs_);
        return S_OK;
    }

    HRESULT hr = allocator_->Commit();
    if (FAILED(hr)) {
        LeaveCriticalSection(cs_);
        return hr;
    }

    stop_event_ = CreateEventW(NULL, TRUE, FALSE, NULL);
    run_event_ = CreateEventW(NULL, TRUE, FALSE, NULL);
    InterlockedExchange(&running_flag_, 0);
    thread_ = CreateThread(NULL, 0, ThreadProc, this, 0, NULL);
    if (!thread_) {
        CloseHandle(stop_event_);
        CloseHandle(run_event_);
        stop_event_ = NULL;
        run_event_ = NULL;
        allocator_->Decommit();
        LeaveCriticalSection(cs_);
        return HRESULT_FROM_WIN32(GetLastError());
    }
    LeaveCriticalSection(cs_);
    return S_OK;
}

HRESULT PhoneCamPin::Inactive() {
    HANDLE th = NULL;
    HANDLE stop_ev = NULL;
    HANDLE run_ev = NULL;
    IMemAllocator *alloc = NULL;

    EnterCriticalSection(cs_);
    th = thread_;
    stop_ev = stop_event_;
    run_ev = run_event_;
    alloc = allocator_;
    if (alloc) alloc->AddRef();
    thread_ = NULL;
    stop_event_ = NULL;
    run_event_ = NULL;
    InterlockedExchange(&running_flag_, 0);
    LeaveCriticalSection(cs_);

    if (stop_ev) SetEvent(stop_ev);
    if (run_ev) SetEvent(run_ev);
    if (alloc) {
        alloc->Decommit();
        alloc->Release();
    }
    if (th) {
        WaitForSingleObject(th, 5000);
        CloseHandle(th);
    }
    if (stop_ev) CloseHandle(stop_ev);
    if (run_ev) CloseHandle(run_ev);
    return S_OK;
}

void PhoneCamPin::Run() {
    InterlockedExchange(&running_flag_, 1);
    if (run_event_) SetEvent(run_event_);
}

void PhoneCamPin::Pause() {
    InterlockedExchange(&running_flag_, 0);
    if (run_event_) ResetEvent(run_event_);
}

DWORD WINAPI PhoneCamPin::ThreadProc(LPVOID param) {
    ((PhoneCamPin *)param)->StreamLoop();
    return 0;
}

void PhoneCamPin::StreamLoop() {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    uint8_t *src_buf = (uint8_t *)malloc(PHONECAM_SLOT_BYTES);
    uint8_t *scaled_buf = (uint8_t *)malloc(PHONECAM_SLOT_BYTES);
    if (!src_buf || !scaled_buf) {
        free(src_buf);
        free(scaled_buf);
        CoUninitialize();
        return;
    }

    EnterCriticalSection(cs_);
    IMemInputPin *in_pin = input_pin_;
    IMemAllocator *alloc = allocator_;
    if (in_pin) in_pin->AddRef();
    if (alloc) alloc->AddRef();
    VIDEOINFOHEADER vih = *(const VIDEOINFOHEADER *)mt_.pbFormat;
    int pin_w = vih.bmiHeader.biWidth;
    int raw_h = vih.bmiHeader.biHeight;
    int pin_h = (raw_h < 0) ? -raw_h : raw_h;
    bool top_down_rgb = (raw_h < 0);
    int sub_idx = SubtypeIndex(mt_.subtype);
    LONGLONG avg_time = vih.AvgTimePerFrame > 0 ? vih.AvgTimePerFrame : 333333LL;
    LeaveCriticalSection(cs_);

    if (!in_pin || !alloc || sub_idx < 0) {
        if (in_pin) in_pin->Release();
        if (alloc) alloc->Release();
        free(src_buf);
        free(scaled_buf);
        CoUninitialize();
        return;
    }

    DWORD frame_ms = (DWORD)(avg_time / 10000LL);
    if (frame_ms < 4) frame_ms = 4;
    if (frame_ms > 200) frame_ms = 200;

    LARGE_INTEGER qpc_freq, qpc_start;
    QueryPerformanceFrequency(&qpc_freq);
    QueryPerformanceCounter(&qpc_start);

    uint64_t last_fid = 0;
    bool have_last_frame = false;
    int last_src_w = 0, last_src_h = 0;
    REFERENCE_TIME prev_rt = -1;
    bool sent_first = false;

    while (WaitForSingleObject(stop_event_, 0) != WAIT_OBJECT_0) {
        if (InterlockedCompareExchange(&running_flag_, 0, 0) == 0) {
            HANDLE waits[2] = {stop_event_, run_event_};
            DWORD r = WaitForMultipleObjects(2, waits, FALSE, 50);
            if (r == WAIT_OBJECT_0) break;
            continue;
        }

        shm_.EnsureOpen(false);
        HANDLE ev = shm_.EventHandle();
        if (ev) {
            HANDLE waits[2] = {stop_event_, ev};
            DWORD r = WaitForMultipleObjects(2, waits, FALSE, frame_ms);
            if (r == WAIT_OBJECT_0) break;
        } else {
            if (WaitForSingleObject(stop_event_, frame_ms) == WAIT_OBJECT_0) break;
        }

        if (InterlockedCompareExchange(&running_flag_, 0, 0) == 0) continue;

        int src_w = 0, src_h = 0;
        uint64_t fid = 0;
        ShmReader::ReadResult rr = shm_.ReadLatestFrame(
            src_buf, PHONECAM_SLOT_BYTES, have_last_frame ? last_fid : 0, &src_w, &src_h, &fid);
        if (rr == ShmReader::ReadNew) {
            last_fid = fid;
            last_src_w = src_w;
            last_src_h = src_h;
            have_last_frame = true;
        } else if (rr == ShmReader::ReadError && !shm_.EnsureOpen(false)) {
            have_last_frame = false;
            last_fid = 0;
        }

        IMediaSample *sample = NULL;
        HRESULT hr = alloc->GetBuffer(&sample, NULL, NULL, 0);
        if (FAILED(hr) || !sample) {
            if (WaitForSingleObject(stop_event_, 5) == WAIT_OBJECT_0) break;
            continue;
        }

        /* Handle dynamic format/stride change requested by downstream renderer */
        AM_MEDIA_TYPE *dyn_mt = NULL;
        if (sample->GetMediaType(&dyn_mt) == S_OK && dyn_mt) {
            if (IsSupportedMediaType(dyn_mt)) {
                const VIDEOINFOHEADER *dv = (const VIDEOINFOHEADER *)dyn_mt->pbFormat;
                pin_w = dv->bmiHeader.biWidth;
                raw_h = dv->bmiHeader.biHeight;
                pin_h = (raw_h < 0) ? -raw_h : raw_h;
                top_down_rgb = (raw_h < 0);
                sub_idx = SubtypeIndex(dyn_mt->subtype);
            }
            DeleteMediaType(dyn_mt);
        }

        BYTE *dst = NULL;
        hr = sample->GetPointer(&dst);
        long dst_cap = sample->GetSize();
        DWORD needed = CalcImageBytes(pin_w, pin_h, sub_idx);
        if (FAILED(hr) || !dst || dst_cap < (long)needed) {
            sample->Release();
            continue;
        }

        if (have_last_frame && last_src_w > 0 && last_src_h > 0) {
            if (last_src_w == pin_w && last_src_h == pin_h && (sub_idx == 0 || sub_idx == 1)) {
                memcpy(dst, src_buf, needed);
            } else {
                const uint8_t *i420_ptr = src_buf;
                if (last_src_w != pin_w || last_src_h != pin_h) {
                    ScaleLetterboxI420(src_buf, last_src_w, last_src_h, scaled_buf, pin_w, pin_h);
                    i420_ptr = scaled_buf;
                }
                ConvertI420ToOutput(i420_ptr, pin_w, pin_h, sub_idx, top_down_rgb, dst);
            }
        } else {
            if (sub_idx == 0 || sub_idx == 1) {
                FillBlackI420(dst, pin_w, pin_h);
            } else if (sub_idx == 2) {
                size_t y_sz = (size_t)pin_w * (size_t)pin_h;
                memset(dst, 16, y_sz);
                memset(dst + y_sz, 128, y_sz / 2u);
            } else if (sub_idx == 3) {
                size_t px_pairs = (size_t)pin_w * (size_t)pin_h / 2u;
                for (size_t i = 0; i < px_pairs; i++) {
                    dst[i * 4 + 0] = 16;
                    dst[i * 4 + 1] = 128;
                    dst[i * 4 + 2] = 16;
                    dst[i * 4 + 3] = 128;
                }
            } else {
                memset(dst, 0, needed);
            }
        }

        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        REFERENCE_TIME rt_start = (REFERENCE_TIME)(
            ((double)(now.QuadPart - qpc_start.QuadPart) * 10000000.0) / (double)qpc_freq.QuadPart);
        if (rt_start <= prev_rt) rt_start = prev_rt + 1;
        prev_rt = rt_start;
        REFERENCE_TIME rt_stop = rt_start + avg_time;

        sample->SetActualDataLength((long)needed);
        sample->SetTime(&rt_start, &rt_stop);
        sample->SetSyncPoint(TRUE);
        sample->SetDiscontinuity(!sent_first);
        sent_first = true;

        hr = in_pin->Receive(sample);
        sample->Release();
        if (FAILED(hr)) {
            if (WaitForSingleObject(stop_event_, 10) == WAIT_OBJECT_0) break;
        }
    }

    in_pin->Release();
    alloc->Release();
    free(src_buf);
    free(scaled_buf);
    CoUninitialize();
}

/* ---------------- Class Factory & DLL Exports ---------------- */

class PhoneCamFactory : public IClassFactory {
public:
    PhoneCamFactory() : ref_(1) { InterlockedIncrement(&g_objCount); }
    ~PhoneCamFactory() { InterlockedDecrement(&g_objCount); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = (ULONG)InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }

    STDMETHODIMP CreateInstance(IUnknown *pUnkOuter, REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        PhoneCamFilter *f = new PhoneCamFilter();
        HRESULT hr = f->QueryInterface(riid, ppv);
        f->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) InterlockedIncrement(&g_lockCount);
        else InterlockedDecrement(&g_lockCount);
        return S_OK;
    }

private:
    volatile LONG ref_;
};

static HRESULT SetRegString(HKEY root, const wchar_t *subkey, const wchar_t *val_name, const wchar_t *data) {
    HKEY hk = NULL;
    LONG rc = RegCreateKeyExW(root, subkey, 0, NULL, REG_OPTION_NON_VOLATILE,
                              KEY_WRITE, NULL, &hk, NULL);
    if (rc != ERROR_SUCCESS) return HRESULT_FROM_WIN32(rc);
    rc = RegSetValueExW(hk, val_name, 0, REG_SZ, (const BYTE *)data,
                        (DWORD)((wcslen(data) + 1) * sizeof(wchar_t)));
    RegCloseKey(hk);
    return HRESULT_FROM_WIN32(rc);
}

extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    (void)lpvReserved;
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_hInst = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}

extern "C" HRESULT STDAPICALLTYPE DllCanUnloadNow(void) {
    return (g_objCount == 0 && g_lockCount == 0) ? S_OK : S_FALSE;
}

extern "C" HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!IsEqualGUID(rclsid, PCAM_CLSID_Filter)) return CLASS_E_CLASSNOTAVAILABLE;
    PhoneCamFactory *fac = new PhoneCamFactory();
    HRESULT hr = fac->QueryInterface(riid, ppv);
    fac->Release();
    return hr;
}

static void BuildClsidKey(wchar_t *out, size_t cap, const wchar_t *suffix) {
    CopyWStr(out, cap, L"CLSID\\");
    size_t len = wcslen(out);
    CopyWStr(out + len, cap - len, PCAM_CLSID_STR);
    if (suffix && suffix[0]) {
        len = wcslen(out);
        CopyWStr(out + len, cap - len, suffix);
    }
}

extern "C" HRESULT STDAPICALLTYPE DllRegisterServer(void) {
    wchar_t dll_path[MAX_PATH] = {0};
    if (GetModuleFileNameW(g_hInst, dll_path, MAX_PATH) == 0) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    wchar_t clsid_key[128];
    wchar_t inproc_key[160];
    BuildClsidKey(clsid_key, 128, NULL);
    BuildClsidKey(inproc_key, 160, L"\\InprocServer32");

    HRESULT hr = SetRegString(HKEY_CLASSES_ROOT, clsid_key, NULL, PCAM_FRIENDLY_NAME);
    if (FAILED(hr)) return hr;
    hr = SetRegString(HKEY_CLASSES_ROOT, inproc_key, NULL, dll_path);
    if (FAILED(hr)) return hr;
    hr = SetRegString(HKEY_CLASSES_ROOT, inproc_key, L"ThreadingModel", L"Both");
    if (FAILED(hr)) return hr;

    HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IFilterMapper2 *mapper = NULL;
    hr = CoCreateInstance(PCAM_CLSID_FilterMapper2, NULL, CLSCTX_INPROC_SERVER,
                          IID_IFilterMapper2, (void **)&mapper);
    if (SUCCEEDED(hr) && mapper) {
        REGPINTYPES pin_types = { &PCAM_MEDIATYPE_Video, &GUID_NULL };
        REGFILTERPINS pin_info;
        memset(&pin_info, 0, sizeof(pin_info));
        pin_info.strName = (LPWSTR)L"Capture";
        pin_info.bRendered = FALSE;
        pin_info.bOutput = TRUE;
        pin_info.bZero = FALSE;
        pin_info.bMany = FALSE;
        pin_info.clsConnectsToFilter = NULL;
        pin_info.strConnectsToPin = NULL;
        pin_info.nMediaTypes = 1;
        pin_info.lpMediaType = &pin_types;

        REGFILTER2 rf2;
        memset(&rf2, 0, sizeof(rf2));
        rf2.dwVersion = 1;
        rf2.dwMerit = MERIT_DO_NOT_USE;
        rf2.cPins = 1;
        rf2.rgPins = &pin_info;

        IMoniker *moniker = NULL;
        hr = mapper->RegisterFilter(PCAM_CLSID_Filter, PCAM_FRIENDLY_NAME, &moniker,
                                    &PCAM_CLSID_VideoInputDeviceCategory, PCAM_FRIENDLY_NAME, &rf2);
        if (SUCCEEDED(hr) && moniker) {
            IPropertyBag *bag = NULL;
            if (SUCCEEDED(moniker->BindToStorage(NULL, NULL, IID_IPropertyBag, (void **)&bag)) && bag) {
                VARIANT var;
                VariantInit(&var);
                var.vt = VT_BSTR;
                var.bstrVal = SysAllocString(PCAM_FRIENDLY_NAME);
                bag->Write(L"FriendlyName", &var);
                VariantClear(&var);

                var.vt = VT_BSTR;
                var.bstrVal = SysAllocString(PCAM_CLSID_STR);
                bag->Write(L"CLSID", &var);
                VariantClear(&var);
                bag->Release();
            }
            moniker->Release();
        }
        mapper->Release();
    }
    if (SUCCEEDED(co_hr)) CoUninitialize();
    return hr;
}

extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer(void) {
    HRESULT co_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IFilterMapper2 *mapper = NULL;
    if (SUCCEEDED(CoCreateInstance(PCAM_CLSID_FilterMapper2, NULL, CLSCTX_INPROC_SERVER,
                                   IID_IFilterMapper2, (void **)&mapper)) && mapper) {
        mapper->UnregisterFilter(&PCAM_CLSID_VideoInputDeviceCategory, PCAM_FRIENDLY_NAME, PCAM_CLSID_Filter);
        mapper->Release();
    }
    if (SUCCEEDED(co_hr)) CoUninitialize();

    wchar_t clsid_key[128];
    BuildClsidKey(clsid_key, 128, NULL);
    RegDeleteTreeW(HKEY_CLASSES_ROOT, clsid_key);
    return S_OK;
}
