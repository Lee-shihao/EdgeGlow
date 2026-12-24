#include "camera_mf.h"

#include "camera_warmup.h"
#include "logger/logger.h"
#include "video_convert.h"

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

template <class T>
void SafeRelease(T** ppT) {
    if (*ppT) {
        (*ppT)->Release();
        *ppT = nullptr;
    }
}

// 只允许一个在途读取。回调持有自身引用，超时退出后不会访问栈上状态。
class ReaderCallback final : public IMFSourceReaderCallback {
public:
    ReaderCallback() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~ReaderCallback() { SafeRelease(&sample_); if (event_) CloseHandle(event_); }
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFSourceReaderCallback)) {
            *out = static_cast<IMFSourceReaderCallback*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG refs = InterlockedDecrement(&refs_);
        if (!refs) delete this;
        return refs;
    }
    STDMETHODIMP OnReadSample(HRESULT hr, DWORD, DWORD flags, LONGLONG ts, IMFSample* sample) override {
        AcquireSRWLockExclusive(&lock_);
        SafeRelease(&sample_);
        sample_ = sample;
        if (sample_) sample_->AddRef();
        hr_ = hr; flags_ = flags; timestamp_ = ts;
        SetEvent(event_);
        ReleaseSRWLockExclusive(&lock_);
        return S_OK;
    }
    STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
    STDMETHODIMP OnFlush(DWORD) override { return S_OK; }
    HRESULT Read(IMFSourceReader* reader, HANDLE cancel, DWORD timeout,
                 DWORD* flags, LONGLONG* timestamp, IMFSample** sample) {
        if (!event_) return E_OUTOFMEMORY;
        ResetEvent(event_);
        const HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                              nullptr, nullptr, nullptr, nullptr);
        if (FAILED(hr)) return hr;
        HANDLE waits[2] = {event_, cancel};
        const DWORD result = WaitForMultipleObjects(cancel ? 2 : 1, waits, FALSE, timeout);
        if (cancel && result == WAIT_OBJECT_0 + 1) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        if (result != WAIT_OBJECT_0) return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        AcquireSRWLockExclusive(&lock_);
        const HRESULT status = hr_;
        *flags = flags_; *timestamp = timestamp_;
        *sample = sample_; sample_ = nullptr;
        ReleaseSRWLockExclusive(&lock_);
        return status;
    }
private:
    volatile LONG refs_ = 1;
    HANDLE event_;
    SRWLOCK lock_ = SRWLOCK_INIT;
    IMFSample* sample_ = nullptr;
    HRESULT hr_ = S_OK;
    DWORD flags_ = 0;
    LONGLONG timestamp_ = 0;
};

// 隐私安全：任何退出路径（含 goto cleanup）都擦除原始帧缓冲。
struct SecureFrameBuffer {
    std::vector<uint8_t> data;
    ~SecureFrameBuffer() {
        if (!data.empty()) {
            SecureZeroMemory(data.data(), data.size());
        }
    }
};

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
    LOG_DEBUG(L"Camera subsystem initialized (com=%d mf=%d)",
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

namespace {

// 一次设备会话抓拍 frame_count 帧（1 或 2）：
// 打开设备 -> 预热至 AE/AWB 收敛 -> 第 1 帧 -> 保持会话 hold_ms -> 第 2 帧 -> 关闭。
CaptureStatus CaptureSession(CaptureFrame* frames, int frame_count, unsigned hold_ms,
                             CaptureTransform* out_transform, HANDLE cancel_event = nullptr)
{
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
    VideoPixelFormat format = VideoPixelFormat::Unknown;
    GUID subtype = {};
    bool negotiated = false;
    ReaderCallback* callback = new ReaderCallback();

    CaptureStatus result = CaptureStatus::CAPTURE_FAILED;
    if (cancel_event && WaitForSingleObject(cancel_event, 0) == WAIT_OBJECT_0) {
        SafeRelease(&callback);
        return CaptureStatus::CANCELLED;
    }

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
        result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == MF_E_HW_MFT_FAILED_START_STREAMING)
                 ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
        goto cleanup;
    }

    // 3. 创建 SourceReader 并尝试开启硬件/SIMD 色彩转换（输出 RGB24）
    stage = L"create source reader";
    hr = MFCreateAttributes(&pReaderConfig, 2);
    if (SUCCEEDED(hr)) {
        (void)pReaderConfig->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        hr = pReaderConfig->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, callback);
    }
    if (FAILED(hr)) { last_hr = hr; goto cleanup; }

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
            LOG_DEBUG(L"Camera RGB24 negotiation failed hr=0x%08lX; using native media type fallback",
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
            result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == MF_E_HW_MFT_FAILED_START_STREAMING)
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
        format = VideoPixelFormat::Rgb24;
    } else if (IsEqualGUID(subtype, MFVideoFormat_RGB32)) {
        format = VideoPixelFormat::Rgb32;
    } else if (IsEqualGUID(subtype, MFVideoFormat_YUY2)) {
        format = VideoPixelFormat::Yuy2;
    } else if (IsEqualGUID(subtype, MFVideoFormat_NV12)) {
        format = VideoPixelFormat::Nv12;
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
        case VideoPixelFormat::Rgb24: defaultStride = (LONG)(width * 3); break;
        case VideoPixelFormat::Rgb32: defaultStride = (LONG)(width * 4); break;
        case VideoPixelFormat::Yuy2:  defaultStride = (LONG)(width * 2); break;
        default:                      defaultStride = (LONG)width; break;
        }
    }

    // 4. 预热 + 输出各帧（全部在同一个设备会话内完成）
    //    预热：读帧直到 AE/AWB 稳定（连续 2 帧几乎不变），再取这一帧。
    //    计时从「首帧到达」起算：打开流与首帧延时（实测约 560ms）不应
    //    占用 AE 收敛预算。上限 kMaxMs 有界退出，不卡死。
    //    过曝帧（luma >= 235）不视为收敛，继续等 AE 回落；
    //    到上限仍过曝则直接交帧。
    {
    stage = L"read frames";
    const ULONGLONG captureOpenTick = GetTickCount64();
    ULONGLONG warmupStart = captureOpenTick;
    bool firstFrameSeen = false;
    int frameIdx = 0;
    int stableStreak = 0;
    bool hasSignature = false;
    bool converged = false;
    CameraWarmup::FrameSignature prevSig = {};
    uint32_t warmupElapsed = 0;
    LONGLONG lastSampleTs = 0;             // 最近一次读取到的样本时间戳（100ns）
    SecureFrameBuffer frameBuffer;
    std::vector<uint8_t>& topDownRgb = frameBuffer.data;

    for (;;) {
        if (cancel_event && WaitForSingleObject(cancel_event, 0) == WAIT_OBJECT_0) {
            result = CaptureStatus::CANCELLED; goto cleanup;
        }
        if (!firstFrameSeen) {
            // 等首帧也要有界，防止设备无响应时死循环。
            if (GetTickCount64() - captureOpenTick > CameraWarmup::kMaxMs) {
                break;
            }
        } else {
            warmupElapsed = static_cast<uint32_t>(GetTickCount64() - warmupStart);
            if (warmupElapsed > CameraWarmup::kMaxMs) {
                break;
            }
        }
        DWORD flags = 0;
        LONGLONG llTimeStamp = 0;
        SafeRelease(&pSample);
        SafeRelease(&pBuffer);

        hr = callback->Read(pReader, cancel_event, firstFrameSeen ? 1500 : 3000,
                            &flags, &llTimeStamp, &pSample);

        if (FAILED(hr)) {
            last_hr = hr;
            result = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? CaptureStatus::CANCELLED :
                     (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == MF_E_HW_MFT_FAILED_START_STREAMING)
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

        hr = pSample->ConvertToContiguousBuffer(&pBuffer);
        if (FAILED(hr) || !pBuffer) {
            last_hr = FAILED(hr) ? hr : E_FAIL;
            result = CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        BYTE* pRawData = nullptr;
        DWORD maxLen = 0, curLen = 0;
        hr = pBuffer->Lock(&pRawData, &maxLen, &curLen);
        if (FAILED(hr) || !pRawData) {
            last_hr = FAILED(hr) ? hr : E_FAIL;
            result = CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        const bool converted = ConvertVideoFrameToRgb24(
            pRawData, width, height, static_cast<int32_t>(defaultStride), format, topDownRgb);
        (void)pBuffer->Unlock();
        SafeRelease(&pBuffer);
        SafeRelease(&pSample);
        if (!converted) {
            last_hr = E_FAIL;
            result = CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        lastSampleTs = llTimeStamp;
        if (!firstFrameSeen) {
            firstFrameSeen = true;
            warmupStart = GetTickCount64();   // AE 收敛计时从首帧到达开始
        }
        ++frameIdx;
        warmupElapsed = static_cast<uint32_t>(GetTickCount64() - warmupStart);

        const CameraWarmup::FrameSignature sig =
            CameraWarmup::ComputeSignature(topDownRgb.data(), (int)width, (int)height);
        if (CameraWarmup::ShouldConverge(hasSignature, prevSig, sig, frameIdx, stableStreak)) {
            converged = true;
            break;
        }
        stableStreak = (hasSignature && CameraWarmup::IsStable(prevSig, sig))
                           ? stableStreak + 1 : 0;
        prevSig = sig;
        hasSignature = true;
    }
    if (frameIdx == 0) {
        last_hr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        result = CaptureStatus::CAPTURE_FAILED;
        goto cleanup;
    }

    // 5. 面积平均缩放并居中填充到 192x192，消除高倍缩小时的混叠
    stage = L"resize";
    {
        const double scale = 192.0 / static_cast<double>(std::max(width, height));
        content_w = std::clamp(static_cast<int>(std::lround(static_cast<double>(width) * scale)), 1, 192);
        content_h = std::clamp(static_cast<int>(std::lround(static_cast<double>(height) * scale)), 1, 192);
        content_x = (192 - content_w) / 2;
        content_y = (192 - content_h) / 2;

        if (out_transform) {
            out_transform->src_width = (int)width;
            out_transform->src_height = (int)height;
            out_transform->content_x = content_x;
            out_transform->content_y = content_y;
            out_transform->content_width = content_w;
            out_transform->content_height = content_h;
        }

        // 把当前 topDownRgb 转成 192x192 写入 frames[index]。
        const auto write_frame = [&](int index) -> bool {
            uint8_t* base = frames[index].rgb192;
            if (base == nullptr) {
                return false;
            }
            memset(base, 0, 192 * 192 * 3);
            uint8_t* dst = base + static_cast<size_t>(content_y) * 192 * 3 +
                           static_cast<size_t>(content_x) * 3;
            const int resized = stbir_resize_uint8_area(
                topDownRgb.data(), (int)width, (int)height, 0,
                dst, content_w, content_h, 192 * 3,
                STBIR_RGB);
            if (resized == 0) {
                return false;
            }
            double lumaSum = 0.0;
            const size_t pixelCount = static_cast<size_t>(content_w) * static_cast<size_t>(content_h);
            for (int y = 0; y < content_h; ++y) {
                const uint8_t* row = dst + static_cast<size_t>(y) * 192 * 3;
                for (int x = 0; x < content_w; ++x) {
                    const int idx = x * 3;
                    lumaSum += 0.299 * row[idx] + 0.587 * row[idx + 1] + 0.114 * row[idx + 2];
                }
            }
            frames[index].avg_luma = pixelCount > 0
                                         ? (float)(lumaSum / static_cast<double>(pixelCount))
                                         : 0.0f;
            frames[index].tick_ms = GetTickCount64();
            return true;
        };

        if (!write_frame(0)) {
            last_hr = E_FAIL;
            result = CaptureStatus::CAPTURE_FAILED;
            goto cleanup;
        }
        LOG_DEBUG(L"Camera warmup: frames=%d converged=%d ms=%u luma=%.1f",
                  frameIdx, converged ? 1 : 0, warmupElapsed, frames[0].avg_luma);

        // 6. 同一会话内保持 hold_ms 后再抓第 2 帧（不重新打开设备）。
        //    用于“连续两帧确认”：两帧时间间隔为 hold_ms。
        if (frame_count >= 2) {
            stage = L"second frame";
            const ULONGLONG holdStart = GetTickCount64();
            if (hold_ms > 0) {
                if (cancel_event && WaitForSingleObject(cancel_event, hold_ms) == WAIT_OBJECT_0) {
                    result = CaptureStatus::CANCELLED; goto cleanup;
                }
                if (!cancel_event) Sleep(hold_ms);
            }
            const LONGLONG targetTs = (lastSampleTs > 0)
                ? lastSampleTs + static_cast<LONGLONG>(hold_ms) * 10000LL
                : 0;
            const ULONGLONG deadline = holdStart + hold_ms + 2000ULL;
            bool secondReady = false;
            for (int tries = 0; tries < 240; ++tries) {
                SafeRelease(&pSample);
                SafeRelease(&pBuffer);
                DWORD flags = 0;
                LONGLONG llTimeStamp = 0;
                hr = callback->Read(pReader, cancel_event, 1500, &flags, &llTimeStamp, &pSample);
                if (FAILED(hr)) {
                    last_hr = hr;
                    result = (hr == E_ACCESSDENIED || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == MF_E_HW_MFT_FAILED_START_STREAMING)
                                 ? CaptureStatus::DEVICE_BUSY : CaptureStatus::CAPTURE_FAILED;
                    goto cleanup;
                }
                if (flags & MF_SOURCE_READERF_ERROR) {
                    last_hr = E_FAIL;
                    result = CaptureStatus::CAPTURE_FAILED;
                    goto cleanup;
                }
                if (!pSample) {
                    if (GetTickCount64() > deadline) {
                        break;
                    }
                    Sleep(10);
                    continue;
                }
                if (targetTs > 0) {
                    LONGLONG sampleTs = 0;
                    (void)pSample->GetSampleTime(&sampleTs);
                    // 丢弃保持期间缓存的旧帧，直到样本时间达到目标（含容差）。
                    const LONGLONG tolerance = static_cast<LONGLONG>(200) * 10000LL;
                    if (sampleTs < targetTs - tolerance && GetTickCount64() <= deadline) {
                        continue;
                    }
                }
                hr = pSample->ConvertToContiguousBuffer(&pBuffer);
                if (FAILED(hr) || !pBuffer) {
                    last_hr = FAILED(hr) ? hr : E_FAIL;
                    result = CaptureStatus::CAPTURE_FAILED;
                    goto cleanup;
                }
                BYTE* pSecondRaw = nullptr;
                DWORD maxLen = 0, curLen = 0;
                hr = pBuffer->Lock(&pSecondRaw, &maxLen, &curLen);
                if (FAILED(hr) || !pSecondRaw) {
                    last_hr = FAILED(hr) ? hr : E_FAIL;
                    result = CaptureStatus::CAPTURE_FAILED;
                    goto cleanup;
                }
                const bool converted = ConvertVideoFrameToRgb24(
                    pSecondRaw, width, height, static_cast<int32_t>(defaultStride), format, topDownRgb);
                (void)pBuffer->Unlock();
                SafeRelease(&pBuffer);
                SafeRelease(&pSample);
                if (!converted) {
                    last_hr = E_FAIL;
                    result = CaptureStatus::CAPTURE_FAILED;
                    goto cleanup;
                }
                secondReady = true;
                break;
            }
            if (!secondReady) {
                last_hr = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                result = CaptureStatus::CAPTURE_FAILED;
                goto cleanup;
            }
            if (!write_frame(1)) {
                last_hr = E_FAIL;
                result = CaptureStatus::CAPTURE_FAILED;
                goto cleanup;
            }
            LOG_DEBUG(L"Camera pair: hold=%ums luma1=%.1f luma2=%.1f",
                      hold_ms, frames[0].avg_luma, frames[1].avg_luma);
        }
        result = CaptureStatus::SUCCESS;
    }
    } // end warmup/resize scope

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
    SafeRelease(&callback);

    const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - start_time).count();
    if (result == CaptureStatus::SUCCESS) {
        LOG_DEBUG(L"Camera capture ok in %lld ms (src=%ux%u format=%d content=%dx%d+%d+%d frames=%d)",
                  elapsedMs, width, height, static_cast<int>(format),
                  content_w, content_h, content_x, content_y, frame_count);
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

} // namespace

CaptureStatus Camera_Capture(CaptureFrame* frame, CaptureTransform* transform, HANDLE cancel_event) {
    if (!frame || !frame->rgb192) return CaptureStatus::CAPTURE_FAILED;
    frame->tick_ms = 0;
    return CaptureSession(frame, 1, 0, transform, cancel_event);
}

CaptureStatus Camera_CaptureFrame192(uint8_t* out_rgb192, float* out_avg_luma,
                                     CaptureTransform* out_transform) {
    if (!out_rgb192) return CaptureStatus::CAPTURE_FAILED;
    CaptureFrame frame;
    frame.rgb192 = out_rgb192;
    frame.avg_luma = 0.0f;
    frame.tick_ms = 0;
    const CaptureStatus status = CaptureSession(&frame, 1, 0, out_transform);
    if (out_avg_luma != nullptr) {
        *out_avg_luma = frame.avg_luma;
    }
    return status;
}

CaptureStatus Camera_CapturePair192(CaptureFrame* first, CaptureFrame* second,
                                    CaptureTransform* out_transform, unsigned hold_ms) {
    if (first == nullptr || second == nullptr ||
        first->rgb192 == nullptr || second->rgb192 == nullptr) {
        return CaptureStatus::CAPTURE_FAILED;
    }
    CaptureFrame frames[2] = {*first, *second};
    const CaptureStatus status = CaptureSession(frames, 2, hold_ms, out_transform);
    first->avg_luma = frames[0].avg_luma;
    first->tick_ms = frames[0].tick_ms;
    second->avg_luma = frames[1].avg_luma;
    second->tick_ms = frames[1].tick_ms;
    return status;
}
