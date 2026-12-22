#include "camera_mf.h"

#include "logger/logger.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "../third_party/stb_image_resize2.h"

namespace {

bool g_comInitialized = false;
bool g_mfInitialized = false;
bool g_rgb24Unavailable = false;

const int kEmptySampleRetryLimit = 20;

enum VideoPixelFormat {
    VPF_UNKNOWN = 0,
    VPF_RGB24,
    VPF_RGB32,
    VPF_YUY2,
    VPF_NV12
};

template <class T>
void SafeRelease(T** ppT) {
    if (*ppT) {
        (*ppT)->Release();
        *ppT = nullptr;
    }
}

inline BYTE ClampByte(int value) {
    if (value < 0) return 0;
    if (value > 255) return 255;
    return static_cast<BYTE>(value);
}

inline void YuvToRgb(int y, int u, int v, BYTE* out) {
    const int c = y - 16;
    const int d = u - 128;
    const int e = v - 128;
    const int r = (298 * c + 409 * e + 128) >> 8;
    const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
    const int b = (298 * c + 516 * d + 128) >> 8;
    out[0] = ClampByte(r);
    out[1] = ClampByte(g);
    out[2] = ClampByte(b);
}

bool ConvertToRgb24(const BYTE* data, UINT32 width, UINT32 height, LONG stride,
                    VideoPixelFormat format, std::vector<uint8_t>& out) {
    if (data == nullptr || width == 0 || height == 0) {
        return false;
    }
    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);
    const size_t row_bytes = w * 3;
    const LONG abs_stride = std::abs(stride);
    if (abs_stride == 0) {
        return false;
    }
    out.resize(w * h * 3);

    auto row_ptr = [&](size_t y) -> const BYTE* {
        if (stride < 0) {
            return data + (h - 1 - y) * static_cast<size_t>(abs_stride);
        }
        return data + y * static_cast<size_t>(abs_stride);
    };

    if (format == VPF_RGB24) {
        for (size_t y = 0; y < h; ++y) {
            const BYTE* row = row_ptr(y);
            BYTE* dst = out.data() + y * row_bytes;
            for (size_t x = 0; x < w; ++x) {
                const BYTE* src = row + x * 3;
                dst[x * 3 + 0] = src[2];
                dst[x * 3 + 1] = src[1];
                dst[x * 3 + 2] = src[0];
            }
        }
        return true;
    }

    if (format == VPF_RGB32) {
        for (size_t y = 0; y < h; ++y) {
            const BYTE* row = row_ptr(y);
            BYTE* dst = out.data() + y * row_bytes;
            for (size_t x = 0; x < w; ++x) {
                const BYTE* src = row + x * 4;
                dst[x * 3 + 0] = src[2];
                dst[x * 3 + 1] = src[1];
                dst[x * 3 + 2] = src[0];
            }
        }
        return true;
    }

    if (format == VPF_YUY2) {
        for (size_t y = 0; y < h; ++y) {
            const BYTE* row = row_ptr(y);
            BYTE* dst = out.data() + y * row_bytes;
            size_t x = 0;
            while (x + 1 < w) {
                const size_t offset = x * 2;
                const int y0 = row[offset + 0];
                const int u = row[offset + 1];
                const int y1 = row[offset + 2];
                const int v = row[offset + 3];
                YuvToRgb(y0, u, v, dst + x * 3);
                YuvToRgb(y1, u, v, dst + (x + 1) * 3);
                x += 2;
            }
            if (x < w) {
                const size_t offset = x * 2;
                YuvToRgb(row[offset + 0], row[offset + 1], row[offset + 3], dst + x * 3);
            }
        }
        return true;
    }

    if (format == VPF_NV12) {
        const BYTE* y_plane = data;
        const BYTE* uv_plane = data + static_cast<size_t>(abs_stride) * h;
        for (size_t y = 0; y < h; ++y) {
            const BYTE* y_row = (stride < 0)
                                    ? y_plane + (h - 1 - y) * static_cast<size_t>(abs_stride)
                                    : y_plane + y * static_cast<size_t>(abs_stride);
            const BYTE* uv_row = (stride < 0)
                                     ? uv_plane + (h / 2 - 1 - y / 2) * static_cast<size_t>(abs_stride)
                                     : uv_plane + (y / 2) * static_cast<size_t>(abs_stride);
            BYTE* dst = out.data() + y * row_bytes;
            for (size_t x = 0; x < w; ++x) {
                const size_t uv_index = (x / 2) * 2;
                YuvToRgb(y_row[x], uv_row[uv_index], uv_row[uv_index + 1], dst + x * 3);
            }
        }
        return true;
    }

    return false;
}

} // namespace

bool Camera_InitSubsystem() {
    g_comInitialized = false;
    g_mfInitialized = false;
    g_rgb24Unavailable = false;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        g_comInitialized = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        LOG_ERROR(L"Camera CoInitializeEx failed hr=0x%08lX", (unsigned long)hr);
        return false;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) {
        LOG_ERROR(L"Camera MFStartup failed hr=0x%08lX", (unsigned long)hr);
        if (g_comInitialized) {
            CoUninitialize();
            g_comInitialized = false;
        }
        return false;
    }

    g_mfInitialized = true;
    LOG_INFO(L"Camera subsystem initialized (com=%d mf=%d)",
             g_comInitialized ? 1 : 0, g_mfInitialized ? 1 : 0);
    return true;
}

void Camera_ShutdownSubsystem() {
    if (g_mfInitialized) {
        (void)MFShutdown();
        g_mfInitialized = false;
    }
    if (g_comInitialized) {
        CoUninitialize();
        g_comInitialized = false;
    }
    LOG_INFO(L"Camera subsystem shutdown");
}

CaptureStatus Camera_CaptureFrame192(uint8_t* out_rgb192, float* out_avg_luma,
                                     CaptureTransform* out_transform) {
    if (!out_rgb192) return CaptureStatus::CAPTURE_FAILED;

    const auto start_time = std::chrono::steady_clock::now();

    IMFAttributes* pConfig = nullptr;
    IMFActivate** ppDevices = nullptr;
    UINT32 deviceCount = 0;
    IMFMediaSource* pSource = nullptr;
    IMFAttributes* pReaderConfig = nullptr;
    IMFSourceReader* pReader = nullptr;
    IMFMediaType* pType = nullptr;
    IMFSample* pSample = nullptr;
    IMFMediaBuffer* pBuffer = nullptr;
    UINT32 width = 0, height = 0;
    LONG defaultStride = 0;
    int content_w = 0, content_h = 0, content_x = 0, content_y = 0;
    int empty_retries = 0;
    HRESULT last_hr = S_OK;
    const wchar_t* stage = L"start";
    VideoPixelFormat format = VPF_UNKNOWN;
    GUID subtype = {};
    bool negotiated = false;

    CaptureStatus result = CaptureStatus::CAPTURE_FAILED;

    // 1. 枚举视频采集设备
    stage = L"enum devices";
    HRESULT hr = MFCreateAttributes(&pConfig, 1);
    if (FAILED(hr)) {
        last_hr = hr;
        goto cleanup;
    }

    hr = pConfig->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) {
        last_hr = hr;
        goto cleanup;
    }

    hr = MFEnumDeviceSources(pConfig, &ppDevices, &deviceCount);
    if (FAILED(hr) || deviceCount == 0) {
        last_hr = hr;
        result = CaptureStatus::NO_CAMERA_FOUND;
        goto cleanup;
    }

    // 2. 激活默认摄像头（检测会议占用）
    stage = L"activate device";
    hr = ppDevices[0]->ActivateObject(IID_PPV_ARGS(&pSource));
    if (FAILED(hr)) {
        last_hr = hr;
        result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED)
                 ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
        goto cleanup;
    }

    // 3. 创建 SourceReader 并尝试开启硬件/SIMD 色彩转换（输出 RGB24）
    stage = L"create source reader";
    hr = MFCreateAttributes(&pReaderConfig, 1);
    if (SUCCEEDED(hr)) {
        (void)pReaderConfig->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    hr = MFCreateSourceReaderFromMediaSource(pSource, pReaderConfig, &pReader);
    if (FAILED(hr)) {
        last_hr = hr;
        result = (hr == E_ACCESSDENIED) ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
        goto cleanup;
    }

    negotiated = false;
    if (!g_rgb24Unavailable) {
        stage = L"negotiate RGB24";
        hr = MFCreateMediaType(&pType);
        if (FAILED(hr)) {
            last_hr = hr;
            goto cleanup;
        }
        (void)pType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        (void)pType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB24);

        hr = pReader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pType);
        if (SUCCEEDED(hr)) {
            negotiated = true;
        } else {
            g_rgb24Unavailable = true;
            LOG_WARN(L"Camera RGB24 negotiation failed hr=0x%08lX; using native media type fallback",
                     (unsigned long)hr);
            SafeRelease(&pType);
        }
    }

    if (!negotiated) {
        stage = L"enumerate native media types";
        IMFMediaType* chosen = nullptr;
        for (DWORD index = 0; ; ++index) {
            IMFMediaType* nativeType = nullptr;
            const HRESULT enumHr = pReader->GetNativeMediaType(
                (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, index, &nativeType);
            if (FAILED(enumHr)) {
                break;
            }
            GUID nativeSubtype = {};
            (void)nativeType->GetGUID(MF_MT_SUBTYPE, &nativeSubtype);
            const bool supported =
                IsEqualGUID(nativeSubtype, MFVideoFormat_RGB24) ||
                IsEqualGUID(nativeSubtype, MFVideoFormat_RGB32) ||
                IsEqualGUID(nativeSubtype, MFVideoFormat_YUY2) ||
                IsEqualGUID(nativeSubtype, MFVideoFormat_NV12);
            if (supported) {
                chosen = nativeType;
                break;
            }
            SafeRelease(&nativeType);
        }
        if (chosen == nullptr) {
            LOG_ERROR(L"Camera has no supported native video format");
            g_rgb24Unavailable = false;
            last_hr = MF_E_INVALIDMEDIATYPE;
            result = CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        stage = L"set native media type";
        hr = pReader->SetCurrentMediaType(
            (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, chosen);
        SafeRelease(&chosen);
        if (FAILED(hr)) {
            g_rgb24Unavailable = false;
            last_hr = hr;
            result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED)
                     ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
    }

    // 获取实际协商的格式、宽高与步长（Stride）
    stage = L"read negotiated type";
    SafeRelease(&pType);
    hr = pReader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &pType);
    if (FAILED(hr)) {
        last_hr = hr;
        goto cleanup;
    }

    (void)pType->GetGUID(MF_MT_SUBTYPE, &subtype);
    if (IsEqualGUID(subtype, MFVideoFormat_RGB24)) {
        format = VPF_RGB24;
    } else if (IsEqualGUID(subtype, MFVideoFormat_RGB32)) {
        format = VPF_RGB32;
    } else if (IsEqualGUID(subtype, MFVideoFormat_YUY2)) {
        format = VPF_YUY2;
    } else if (IsEqualGUID(subtype, MFVideoFormat_NV12)) {
        format = VPF_NV12;
    } else {
        LOG_ERROR(L"Camera unsupported media subtype %08lX-%04X-%04X",
                  (unsigned long)subtype.Data1, (unsigned int)subtype.Data2,
                  (unsigned int)subtype.Data3);
        last_hr = MF_E_INVALIDMEDIATYPE;
        goto cleanup;
    }

    (void)MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &width, &height);
    if (width == 0 || height == 0) {
        last_hr = E_FAIL;
        goto cleanup;
    }

    if (FAILED(pType->GetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32*)&defaultStride))) {
        switch (format) {
        case VPF_RGB24: defaultStride = (LONG)(width * 3); break;
        case VPF_RGB32: defaultStride = (LONG)(width * 4); break;
        case VPF_YUY2:  defaultStride = (LONG)(width * 2); break;
        default:        defaultStride = (LONG)width; break;
        }
    }

    // 4. 跳过前 3 帧冷启动黑帧，读取第 4 帧有效图像
    stage = L"read frames";
    for (int frameIdx = 0; frameIdx < 4; ) {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG llTimeStamp = 0;
        SafeRelease(&pSample);

        hr = pReader->ReadSample(
            (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
            0, &streamIndex, &flags, &llTimeStamp, &pSample
        );

        if (FAILED(hr)) {
            last_hr = hr;
            result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED)
                     ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        if (flags & MF_SOURCE_READERF_ERROR) {
            last_hr = E_FAIL;
            result = CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        if (!pSample) {
            if (++empty_retries > kEmptySampleRetryLimit) {
                last_hr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                result = CaptureStatus::CAPTURE_FAILED;
                goto cleanup;
            }
            Sleep(15);
            continue;
        }
        ++frameIdx;
    }

    // 5. 提取第 4 帧内存并转换为 RGB24
    stage = L"extract buffer";
    hr = pSample->ConvertToContiguousBuffer(&pBuffer);
    if (SUCCEEDED(hr) && pBuffer) {
        BYTE* pRawData = nullptr;
        DWORD maxLen = 0, curLen = 0;
        if (SUCCEEDED(pBuffer->Lock(&pRawData, &maxLen, &curLen)) && pRawData) {
            std::vector<uint8_t> topDownRgb;
            if (!ConvertToRgb24(pRawData, width, height, defaultStride, format, topDownRgb)) {
                (void)pBuffer->Unlock();
                last_hr = E_FAIL;
                goto cleanup;
            }

            // 等比例缩放并居中填充到 192x192，避免直接拉伸破坏宽高比
            const double scale = 192.0 / static_cast<double>(std::max(width, height));
            content_w = std::clamp(static_cast<int>(std::lround(static_cast<double>(width) * scale)), 1, 192);
            content_h = std::clamp(static_cast<int>(std::lround(static_cast<double>(height) * scale)), 1, 192);
            content_x = (192 - content_w) / 2;
            content_y = (192 - content_h) / 2;

            memset(out_rgb192, 0, 192 * 192 * 3);
            uint8_t* dst = out_rgb192 + static_cast<size_t>(content_y) * 192 * 3 +
                           static_cast<size_t>(content_x) * 3;
            stbir_resize_uint8_linear(
                topDownRgb.data(), (int)width, (int)height, 0,
                dst, content_w, content_h, 192 * 3,
                STBIR_RGB);

            if (out_transform) {
                out_transform->src_width = (int)width;
                out_transform->src_height = (int)height;
                out_transform->content_x = content_x;
                out_transform->content_y = content_y;
                out_transform->content_width = content_w;
                out_transform->content_height = content_h;
            }

            // 仅在有效图像区域内计算平均亮度，避免黑边拉低亮度
            if (out_avg_luma) {
                double lumaSum = 0.0;
                const size_t pixelCount = static_cast<size_t>(content_w) * static_cast<size_t>(content_h);
                for (int y = 0; y < content_h; ++y) {
                    const uint8_t* row = dst + static_cast<size_t>(y) * 192 * 3;
                    for (int x = 0; x < content_w; ++x) {
                        const int idx = x * 3;
                        lumaSum += 0.299 * row[idx] + 0.587 * row[idx + 1] + 0.114 * row[idx + 2];
                    }
                }
                *out_avg_luma = pixelCount > 0
                                    ? (float)(lumaSum / static_cast<double>(pixelCount))
                                    : 0.0f;
            }

            // 隐私安全：彻底清零内存缓冲区
            SecureZeroMemory(topDownRgb.data(), topDownRgb.size());
            (void)pBuffer->Unlock();
            result = CaptureStatus::SUCCESS;
        } else {
            last_hr = hr;
        }
    } else {
        last_hr = hr;
    }

cleanup:
    SafeRelease(&pBuffer);
    SafeRelease(&pSample);
    SafeRelease(&pType);
    SafeRelease(&pReader);
    SafeRelease(&pReaderConfig);
    if (pSource) {
        (void)pSource->Shutdown(); // 显式关闭硬件流，确保摄像头指示灯立即熄灭
        SafeRelease(&pSource);
    }
    if (ppDevices) {
        for (UINT32 i = 0; i < deviceCount; ++i) {
            SafeRelease(&ppDevices[i]);
        }
        CoTaskMemFree(ppDevices);
    }
    SafeRelease(&pConfig);

    const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - start_time).count();
    if (result == CaptureStatus::SUCCESS) {
        LOG_DEBUG(L"Camera capture ok in %lld ms (src=%ux%u format=%d content=%dx%d+%d+%d)",
                  elapsedMs, width, height, (int)format, content_w, content_h, content_x, content_y);
    } else if (result == CaptureStatus::DEVICE_BUSY) {
        LOG_WARN(L"Camera capture busy at %ls in %lld ms (hr=0x%08lX)",
                 stage, elapsedMs, (unsigned long)last_hr);
    } else if (result == CaptureStatus::NO_CAMERA_FOUND) {
        LOG_WARN(L"Camera capture: no camera found (hr=0x%08lX)", (unsigned long)last_hr);
    } else {
        LOG_WARN(L"Camera capture failed at %ls in %lld ms (hr=0x%08lX)",
                 stage, elapsedMs, (unsigned long)last_hr);
    }
    return result;
}
