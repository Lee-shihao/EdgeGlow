#include "camera_mf.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstring>

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "../third_party/stb_image_resize2.h"

template <class T>
static void SafeRelease(T** ppT) {
    if (*ppT) {
        (*ppT)->Release();
        *ppT = nullptr;
    }
}

bool Camera_InitSubsystem() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return false;
    }
    hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    return SUCCEEDED(hr);
}

void Camera_ShutdownSubsystem() {
    MFShutdown();
    CoUninitialize();
}

CaptureStatus Camera_CaptureFrame192(uint8_t* out_rgb192, float* out_avg_luma) {
    if (!out_rgb192) return CaptureStatus::CAPTURE_FAILED;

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

    CaptureStatus result = CaptureStatus::CAPTURE_FAILED;

    // 1. 枚举视频采集设备
    HRESULT hr = MFCreateAttributes(&pConfig, 1);
    if (FAILED(hr)) goto cleanup;

    hr = pConfig->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) goto cleanup;

    hr = MFEnumDeviceSources(pConfig, &ppDevices, &deviceCount);
    if (FAILED(hr) || deviceCount == 0) {
        result = CaptureStatus::NO_CAMERA_FOUND;
        goto cleanup;
    }

    // 2. 激活默认摄像头（检测会议占用）
    hr = ppDevices[0]->ActivateObject(IID_PPV_ARGS(&pSource));
    if (FAILED(hr)) {
        result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED)
                 ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
        goto cleanup;
    }

    // 3. 创建 SourceReader 并开启硬件/SIMD 色彩转换（输出 RGB24）
    hr = MFCreateAttributes(&pReaderConfig, 1);
    if (SUCCEEDED(hr)) {
        pReaderConfig->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    hr = MFCreateSourceReaderFromMediaSource(pSource, pReaderConfig, &pReader);
    if (FAILED(hr)) {
        result = (hr == E_ACCESSDENIED) ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
        goto cleanup;
    }

    hr = MFCreateMediaType(&pType);
    if (FAILED(hr)) goto cleanup;
    pType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    pType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB24);

    hr = pReader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pType);
    if (FAILED(hr)) {
        result = CaptureStatus::DEVICE_BUSY;
        goto cleanup;
    }

    // 获取实际协商的宽高与步长（Stride）
    SafeRelease(&pType);
    hr = pReader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &pType);
    if (FAILED(hr)) goto cleanup;

    MFGetAttributeSize(pType, MF_MT_FRAME_SIZE, &width, &height);
    if (width == 0 || height == 0) goto cleanup;

    if (FAILED(pType->GetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32*)&defaultStride))) {
        defaultStride = (LONG)(width * 3);
    }

    // 4. 跳过前 3 帧冷启动黑帧，读取第 4 帧有效图像
    for (int frameIdx = 0; frameIdx < 4; ++frameIdx) {
        DWORD streamIndex = 0, flags = 0;
        LONGLONG llTimeStamp = 0;
        SafeRelease(&pSample);

        hr = pReader->ReadSample(
            (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
            0, &streamIndex, &flags, &llTimeStamp, &pSample
        );

        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
            result = CaptureStatus::DEVICE_BUSY;
            goto cleanup;
        }
        if (!pSample) {
            --frameIdx; // 空包重试
            Sleep(15);
            continue;
        }
    }

    // 5. 提取第 4 帧内存并处理正负 Stride 翻转
    hr = pSample->ConvertToContiguousBuffer(&pBuffer);
    if (SUCCEEDED(hr) && pBuffer) {
        BYTE* pRawData = nullptr;
        DWORD maxLen = 0, curLen = 0;
        if (SUCCEEDED(pBuffer->Lock(&pRawData, &maxLen, &curLen)) && pRawData) {
            std::vector<uint8_t> topDownRgb(width * height * 3);
            const size_t rowBytes = (size_t)width * 3;
            const LONG absStride = std::abs(defaultStride);

            if (defaultStride < 0) {
                // Bottom-Up 内存布局：最后一行才是图像顶部
                const BYTE* srcBottom = pRawData + (size_t)(height - 1) * absStride;
                for (UINT32 y = 0; y < height; ++y) {
                    memcpy(topDownRgb.data() + y * rowBytes, srcBottom - y * absStride, rowBytes);
                }
            } else {
                for (UINT32 y = 0; y < height; ++y) {
                    memcpy(topDownRgb.data() + y * rowBytes, pRawData + y * absStride, rowBytes);
                }
            }

            // 注意：MFVideoFormat_RGB24 在 Windows 内存中实际字节序为 BGR，顺便转为 RGB 供 MoveNet 使用
            for (size_t i = 0; i < topDownRgb.size(); i += 3) {
                std::swap(topDownRgb[i], topDownRgb[i + 2]);
            }

            // 缩放至 192x192
            stbir_resize_uint8_linear(
                topDownRgb.data(), (int)width, (int)height, 0,
                out_rgb192, 192, 192, 0,
                STBIR_RGB
            );

            // 计算平均亮度 Luma (用于暗光降级判断)
            if (out_avg_luma) {
                double lumaSum = 0.0;
                const size_t pixelCount = 192 * 192;
                for (size_t i = 0; i < pixelCount * 3; i += 3) {
                    lumaSum += 0.299 * out_rgb192[i] + 0.587 * out_rgb192[i + 1] + 0.114 * out_rgb192[i + 2];
                }
                *out_avg_luma = (float)(lumaSum / pixelCount);
            }

            // 隐私安全：彻底清零内存缓冲区
            SecureZeroMemory(topDownRgb.data(), topDownRgb.size());
            pBuffer->Unlock();
            result = CaptureStatus::SUCCESS;
        }
    }

cleanup:
    SafeRelease(&pBuffer);
    SafeRelease(&pSample);
    SafeRelease(&pType);
    SafeRelease(&pReader);
    SafeRelease(&pReaderConfig);
    if (pSource) {
        pSource->Shutdown(); // 显式关闭硬件流，确保摄像头指示灯立即熄灭
        SafeRelease(&pSource);
    }
    if (ppDevices) {
        for (UINT32 i = 0; i < deviceCount; ++i) {
            SafeRelease(&ppDevices[i]);
        }
        CoTaskMemFree(ppDevices);
    }
    SafeRelease(&pConfig);
    return result;
}
