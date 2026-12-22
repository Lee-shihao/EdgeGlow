#include "inference.h"

#include <cstring>

#ifdef ENABLE_ONNX_MOCK

namespace {
bool g_initialized = false;

// 一个稳定的"正常端坐"姿态，仅用于骨架阶段验证状态机与光晕链路。
const float kMockKeypoints[EG_INFERENCE_KEYPOINTS][3] = {
    {0.32f, 0.50f, 0.92f}, //  0 nose
    {0.29f, 0.46f, 0.30f}, //  1 left eye
    {0.29f, 0.54f, 0.30f}, //  2 right eye
    {0.30f, 0.44f, 0.82f}, //  3 left ear
    {0.30f, 0.56f, 0.82f}, //  4 right ear
    {0.55f, 0.40f, 0.94f}, //  5 left shoulder
    {0.55f, 0.60f, 0.94f}, //  6 right shoulder
    {0.66f, 0.32f, 0.40f}, //  7 left elbow
    {0.66f, 0.68f, 0.40f}, //  8 right elbow
    {0.75f, 0.30f, 0.75f}, //  9 left wrist
    {0.75f, 0.70f, 0.75f}, // 10 right wrist
    {0.72f, 0.36f, 0.20f}, // 11 left hip
    {0.72f, 0.64f, 0.20f}, // 12 right hip
    {0.84f, 0.37f, 0.10f}, // 13 left knee
    {0.84f, 0.63f, 0.10f}, // 14 right knee
    {0.95f, 0.38f, 0.05f}, // 15 left ankle
    {0.95f, 0.62f, 0.05f}  // 16 right ankle
};
} // namespace

bool Inference_Init()
{
    g_initialized = true;
    return true;
}

void Inference_Shutdown()
{
    g_initialized = false;
}

bool Inference_Run(const uint8_t* rgb192,
                   float out_keypoints[EG_INFERENCE_KEYPOINTS][3],
                   float* out_avg_confidence)
{
    if (!g_initialized || rgb192 == nullptr || out_keypoints == nullptr) {
        return false;
    }

    std::memcpy(out_keypoints, kMockKeypoints, sizeof(kMockKeypoints));

    if (out_avg_confidence != nullptr) {
        float sum = 0.0f;
        for (int i = 0; i < EG_INFERENCE_KEYPOINTS; ++i) {
            sum += out_keypoints[i][2];
        }
        *out_avg_confidence = sum / static_cast<float>(EG_INFERENCE_KEYPOINTS);
    }
    return true;
}

#else // ENABLE_ONNX_MOCK

#include <onnxruntime_c_api.h>
#include <windows.h>

#include <cstdio>

namespace {
const OrtApi* g_api = nullptr;
OrtSessionOptions* g_options = nullptr;
OrtSession* g_session = nullptr;
OrtMemoryInfo* g_memoryInfo = nullptr;
OrtAllocator* g_allocator = nullptr;
char* g_inputName = nullptr;
char* g_outputName = nullptr;

bool BuildModelPath(wchar_t* out, DWORD capacity)
{
    wchar_t modulePath[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    wchar_t* slash = wcsrchr(modulePath, L'\\');
    if (slash == nullptr) {
        return false;
    }
    slash[1] = L'\0';
    return swprintf(out, capacity, L"%smodels\\movenet_lightning.onnx", modulePath) > 0;
}
} // namespace

bool Inference_Init()
{
    g_api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (g_api == nullptr) {
        return false;
    }

    if (g_api->CreateSessionOptions(&g_options) != nullptr ||
        g_api->SetIntraOpNumThreads(g_options, 1) != nullptr) {
        return false;
    }

    wchar_t modelPath[MAX_PATH] = {};
    if (!BuildModelPath(modelPath, MAX_PATH)) {
        return false;
    }
    char utf8Path[MAX_PATH * 4] = {};
    const int utf8Length = WideCharToMultiByte(CP_UTF8, 0, modelPath, -1,
                                               utf8Path, MAX_PATH * 4, nullptr, nullptr);
    if (utf8Length <= 0) {
        return false;
    }

    if (g_api->CreateSession(nullptr, utf8Path, g_options, &g_session) != nullptr) {
        return false;
    }
    if (g_api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_memoryInfo) != nullptr) {
        return false;
    }

    g_allocator = g_api->GetAllocatorWithDefaultOptions();
    if (g_api->SessionGetInputName(g_session, 0, g_allocator, &g_inputName) != nullptr ||
        g_api->SessionGetOutputName(g_session, 0, g_allocator, &g_outputName) != nullptr) {
        return false;
    }
    return true;
}

void Inference_Shutdown()
{
    if (g_api == nullptr) {
        return;
    }
    if (g_inputName != nullptr) {
        g_api->Free(g_allocator, g_inputName);
        g_inputName = nullptr;
    }
    if (g_outputName != nullptr) {
        g_api->Free(g_allocator, g_outputName);
        g_outputName = nullptr;
    }
    if (g_memoryInfo != nullptr) {
        g_api->ReleaseMemoryInfo(g_memoryInfo);
        g_memoryInfo = nullptr;
    }
    if (g_session != nullptr) {
        g_api->ReleaseSession(g_session);
        g_session = nullptr;
    }
    if (g_options != nullptr) {
        g_api->ReleaseSessionOptions(g_options);
        g_options = nullptr;
    }
    g_api = nullptr;
}

bool Inference_Run(const uint8_t* rgb192,
                   float out_keypoints[EG_INFERENCE_KEYPOINTS][3],
                   float* out_avg_confidence)
{
    if (g_api == nullptr || g_session == nullptr || rgb192 == nullptr || out_keypoints == nullptr) {
        return false;
    }

    const int64_t inputShape[4] = {1, 192, 192, 3};
    OrtValue* inputTensor = nullptr;
    OrtValue* outputTensor = nullptr;
    const char* inputNames[1] = {g_inputName};
    const char* outputNames[1] = {g_outputName};

    if (g_api->CreateTensor(g_memoryInfo, const_cast<uint8_t*>(rgb192),
                            192u * 192u * 3u * sizeof(uint8_t),
                            inputShape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8,
                            &inputTensor) != nullptr) {
        return false;
    }

    const bool ok = g_api->Run(g_session, nullptr, inputNames,
                               const_cast<const OrtValue**>(&inputTensor), 1,
                               outputNames, 1, &outputTensor) == nullptr;

    if (ok) {
        float* raw = nullptr;
        if (g_api->GetTensorMutableData(outputTensor, reinterpret_cast<void**>(&raw)) == nullptr &&
            raw != nullptr) {
            const size_t count = EG_INFERENCE_KEYPOINTS * 3u;
            for (size_t i = 0; i < count; ++i) {
                reinterpret_cast<float*>(out_keypoints)[i] = raw[i];
            }
            if (out_avg_confidence != nullptr) {
                float sum = 0.0f;
                for (int i = 0; i < EG_INFERENCE_KEYPOINTS; ++i) {
                    sum += out_keypoints[i][2];
                }
                *out_avg_confidence = sum / static_cast<float>(EG_INFERENCE_KEYPOINTS);
            }
        }
    }

    if (outputTensor != nullptr) {
        g_api->ReleaseValue(outputTensor);
    }
    g_api->ReleaseValue(inputTensor);
    return ok;
}

#endif // ENABLE_ONNX_MOCK
