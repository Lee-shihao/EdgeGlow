#include "inference.h"

#include "logger/logger.h"

#include <cstring>
#include <cmath>
#include <vector>

#ifdef ENABLE_ONNX_MOCK

namespace {
bool g_initialized = false;

// 一个稳定的"正常端坐"姿态，仅用于开发阶段验证状态机与光晕链路。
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
    LOG_WARN(L"Inference running in MOCK mode: keypoints are simulated, real vision is NOT active");
    LOG_INFO(L"Inference initialized (MOCK)");
    return true;
}

void Inference_Shutdown()
{
    if (g_initialized) {
        LOG_INFO(L"Inference shutdown (MOCK)");
    }
    g_initialized = false;
}

bool Inference_IsMockMode()
{
    return true;
}

bool Inference_Run(const uint8_t* rgb192,
                   float out_keypoints[EG_INFERENCE_KEYPOINTS][3],
                   float* out_avg_confidence)
{
    if (!g_initialized || rgb192 == nullptr || out_keypoints == nullptr) {
        LOG_WARN(L"Inference_Run rejected in MOCK mode (initialized=%d)",
                 g_initialized ? 1 : 0);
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

#include <algorithm>
#include <cwchar>
#include <vector>

namespace {

const OrtApi* g_api = nullptr;
OrtEnv* g_env = nullptr;
OrtSessionOptions* g_options = nullptr;
OrtSession* g_session = nullptr;
OrtMemoryInfo* g_memoryInfo = nullptr;
OrtAllocator* g_allocator = nullptr;
char* g_inputName = nullptr;
char* g_outputName = nullptr;
bool g_initialized = false;

enum class InputKind {
    Uint8Nhwc,
    Int32Nhwc,
    FloatNhwc,
    FloatNchw
};

InputKind g_inputKind = InputKind::Uint8Nhwc;
ONNXTensorElementDataType g_inputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8;
std::vector<int32_t> g_int32Input;
std::vector<float> g_floatInput;

constexpr int64_t kInputHeight = 192;
constexpr int64_t kInputWidth = 192;
constexpr int64_t kInputChannels = 3;
constexpr size_t kInputElements = 192u * 192u * 3u;
constexpr size_t kOutputFloats = static_cast<size_t>(EG_INFERENCE_KEYPOINTS) * 3u;

void NarrowToWide(const char* source, wchar_t* target, int capacity)
{
    if (target == nullptr || capacity <= 0) {
        return;
    }
    target[0] = L'\0';
    if (source == nullptr) {
        return;
    }
    (void)MultiByteToWideChar(CP_UTF8, 0, source, -1, target, capacity);
    target[capacity - 1] = L'\0';
}

void CleanupInternal()
{
    if (g_api != nullptr && g_allocator != nullptr) {
        if (g_inputName != nullptr) {
            g_allocator->Free(g_allocator, g_inputName);
        }
        if (g_outputName != nullptr) {
            g_allocator->Free(g_allocator, g_outputName);
        }
    }
    if (g_api != nullptr) {
        if (g_memoryInfo != nullptr) {
            g_api->ReleaseMemoryInfo(g_memoryInfo);
        }
        if (g_session != nullptr) {
            g_api->ReleaseSession(g_session);
        }
        if (g_options != nullptr) {
            g_api->ReleaseSessionOptions(g_options);
        }
        if (g_env != nullptr) {
            g_api->ReleaseEnv(g_env);
        }
    }
    g_inputName = nullptr;
    g_outputName = nullptr;
    g_memoryInfo = nullptr;
    g_session = nullptr;
    g_options = nullptr;
    g_env = nullptr;
    g_allocator = nullptr;
    g_api = nullptr;
    g_initialized = false;
}

bool StatusOk(OrtStatus* status, const wchar_t* what)
{
    if (status == nullptr) {
        return true;
    }
    const char* message = (g_api != nullptr) ? g_api->GetErrorMessage(status) : nullptr;
    wchar_t wide[512] = L"unknown";
    NarrowToWide(message, wide, 512);
    LOG_ERROR(L"Inference API failure at %ls: %ls", what, wide);
    if (g_api != nullptr) {
        g_api->ReleaseStatus(status);
    }
    return false;
}

bool ErrorFromOrtStatus(OrtStatus* status, const wchar_t* what)
{
    return StatusOk(status, what);
}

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
    const int result = swprintf(out, capacity, L"%lsmodels\\movenet_lightning.onnx", modulePath);
    return result > 0;
}

bool ReadTensorInfo(const OrtTypeInfo* typeInfo, const wchar_t* label,
                    ONNXTensorElementDataType* outType, std::vector<int64_t>* outDims)
{
    const OrtTensorTypeAndShapeInfo* info = nullptr;
    if (!StatusOk(g_api->CastTypeInfoToTensorInfo(typeInfo, &info),
                  L"CastTypeInfoToTensorInfo")) {
        return false;
    }
    if (info == nullptr) {
        LOG_ERROR(L"Inference %ls is not a tensor", label);
        return false;
    }

    ONNXTensorElementDataType elementType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    if (!StatusOk(g_api->GetTensorElementType(info, &elementType), L"GetTensorElementType")) {
        return false;
    }
    size_t rank = 0;
    if (!StatusOk(g_api->GetDimensionsCount(info, &rank), L"GetDimensionsCount")) {
        return false;
    }
    if (rank > 8) {
        LOG_ERROR(L"Inference %ls rank too large: %llu", label, (unsigned long long)rank);
        return false;
    }
    outDims->assign(rank, 0);
    if (rank > 0 &&
        !StatusOk(g_api->GetDimensions(info, outDims->data(), rank), L"GetDimensions")) {
        return false;
    }

    wchar_t shapeText[256] = L"[";
    for (size_t i = 0; i < outDims->size(); ++i) {
        wchar_t part[48];
        swprintf(part, 48, L"%lld%ls", (long long)(*outDims)[i],
                 (i + 1 < outDims->size()) ? L"," : L"");
        wcscat(shapeText, part);
    }
    wcscat(shapeText, L"]");
    LOG_DEBUG(L"Inference %ls metadata: elemType=%d shape=%ls", label,
             (int)elementType, shapeText);

    *outType = elementType;
    return true;
}

bool IsNhwc192(const std::vector<int64_t>& dims)
{
    return dims.size() == 4 && dims[0] == 1 && dims[1] == kInputHeight &&
           dims[2] == kInputWidth && dims[3] == kInputChannels;
}

bool IsNchw192(const std::vector<int64_t>& dims)
{
    return dims.size() == 4 && dims[0] == 1 && dims[1] == kInputChannels &&
           dims[2] == kInputHeight && dims[3] == kInputWidth;
}

bool SelectInputKind(ONNXTensorElementDataType type, const std::vector<int64_t>& dims)
{
    if (IsNhwc192(dims)) {
        if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8) {
            g_inputKind = InputKind::Uint8Nhwc;
        } else if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32) {
            g_inputKind = InputKind::Int32Nhwc;
        } else if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            g_inputKind = InputKind::FloatNhwc;
        } else {
            return false;
        }
        g_inputType = type;
        return true;
    }
    if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && IsNchw192(dims)) {
        g_inputKind = InputKind::FloatNchw;
        g_inputType = type;
        return true;
    }
    return false;
}

bool ValidateOutput(const std::vector<int64_t>& dims)
{
    if (dims.size() < 2 || dims.back() != 3) {
        LOG_ERROR(L"Inference output last dimension must be 3");
        return false;
    }
    size_t elements = 1;
    for (int64_t dim : dims) {
        if (dim <= 0) {
            LOG_ERROR(L"Inference output has invalid dynamic dimension");
            return false;
        }
        elements *= static_cast<size_t>(dim);
    }
    if (elements != kOutputFloats) {
        LOG_ERROR(L"Inference output too small: %llu floats, expected at least %llu",
                  (unsigned long long)elements, (unsigned long long)kOutputFloats);
        return false;
    }
    return true;
}

} // namespace

bool Inference_IsMockMode()
{
    return false;
}

bool Inference_Init()
{
    CleanupInternal();

    g_api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (g_api == nullptr) {
        LOG_ERROR(L"OrtGetApiBase()->GetApi failed");
        CleanupInternal();
        return false;
    }
    if (!StatusOk(g_api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "EdgeGlow", &g_env), L"CreateEnv")) {
        CleanupInternal();
        return false;
    }
    if (!StatusOk(g_api->CreateSessionOptions(&g_options), L"CreateSessionOptions")) {
        CleanupInternal();
        return false;
    }
    if (!StatusOk(g_api->SetIntraOpNumThreads(g_options, 1), L"SetIntraOpNumThreads")) {
        CleanupInternal();
        return false;
    }

    wchar_t modelPath[MAX_PATH] = {};
    if (!BuildModelPath(modelPath, MAX_PATH)) {
        LOG_ERROR(L"Inference model path could not be built");
        CleanupInternal();
        return false;
    }
    if (GetFileAttributesW(modelPath) == INVALID_FILE_ATTRIBUTES) {
        LOG_ERROR(L"Inference model file not found: %ls", modelPath);
        CleanupInternal();
        return false;
    }

    LOG_DEBUG(L"Loading ONNX model: %ls", modelPath);
    if (!StatusOk(g_api->CreateSession(g_env, modelPath, g_options, &g_session), L"CreateSession")) {
        CleanupInternal();
        return false;
    }
    if (!StatusOk(g_api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_memoryInfo),
                  L"CreateCpuMemoryInfo")) {
        CleanupInternal();
        return false;
    }
    if (!StatusOk(g_api->GetAllocatorWithDefaultOptions(&g_allocator),
                  L"GetAllocatorWithDefaultOptions")) {
        CleanupInternal();
        return false;
    }

    size_t inputCount = 0;
    size_t outputCount = 0;
    if (!ErrorFromOrtStatus(g_api->SessionGetInputCount(g_session, &inputCount),
                            L"SessionGetInputCount") ||
        !ErrorFromOrtStatus(g_api->SessionGetOutputCount(g_session, &outputCount),
                            L"SessionGetOutputCount")) {
        CleanupInternal();
        return false;
    }
    if (inputCount != 1 || outputCount != 1) {
        LOG_ERROR(L"Inference model must have exactly one input/output (in=%llu out=%llu)",
                  (unsigned long long)inputCount, (unsigned long long)outputCount);
        CleanupInternal();
        return false;
    }

    if (!ErrorFromOrtStatus(g_api->SessionGetInputName(g_session, 0, g_allocator, &g_inputName),
                            L"SessionGetInputName") ||
        !ErrorFromOrtStatus(g_api->SessionGetOutputName(g_session, 0, g_allocator, &g_outputName),
                            L"SessionGetOutputName")) {
        CleanupInternal();
        return false;
    }

    OrtTypeInfo* inputTypeInfo = nullptr;
    if (!ErrorFromOrtStatus(g_api->SessionGetInputTypeInfo(g_session, 0, &inputTypeInfo),
                            L"SessionGetInputTypeInfo")) {
        CleanupInternal();
        return false;
    }
    ONNXTensorElementDataType inputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    std::vector<int64_t> inputDims;
    const bool inputRead = ReadTensorInfo(inputTypeInfo, L"input", &inputType, &inputDims);
    g_api->ReleaseTypeInfo(inputTypeInfo);
    if (!inputRead || !SelectInputKind(inputType, inputDims)) {
        LOG_ERROR(L"Inference input must be [1,192,192,3] UINT8/INT32/FLOAT or [1,3,192,192] FLOAT");
        CleanupInternal();
        return false;
    }

    OrtTypeInfo* outputTypeInfo = nullptr;
    if (!ErrorFromOrtStatus(g_api->SessionGetOutputTypeInfo(g_session, 0, &outputTypeInfo),
                            L"SessionGetOutputTypeInfo")) {
        CleanupInternal();
        return false;
    }
    ONNXTensorElementDataType outputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    std::vector<int64_t> outputDims;
    const bool outputRead = ReadTensorInfo(outputTypeInfo, L"output", &outputType, &outputDims);
    g_api->ReleaseTypeInfo(outputTypeInfo);
    if (!outputRead || outputType != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
        !ValidateOutput(outputDims)) {
        LOG_ERROR(L"Inference output must be FLOAT with at least 17x3 values");
        CleanupInternal();
        return false;
    }

    wchar_t inputNameWide[256] = {};
    wchar_t outputNameWide[256] = {};
    NarrowToWide(g_inputName, inputNameWide, 256);
    NarrowToWide(g_outputName, outputNameWide, 256);
    LOG_DEBUG(L"Inference initialized (REAL): input=%ls output=%ls kind=%d",
             inputNameWide, outputNameWide, static_cast<int>(g_inputKind));

    g_int32Input.assign(kInputElements, 0);
    g_floatInput.assign(kInputElements, 0.0f);
    g_initialized = true;
    return true;
}

void Inference_Shutdown()
{
    if (g_initialized) {
        LOG_INFO(L"Inference shutdown (REAL)");
    }
    CleanupInternal();
    g_int32Input.clear();
    g_floatInput.clear();
}

bool Inference_Run(const uint8_t* rgb192,
                   float out_keypoints[EG_INFERENCE_KEYPOINTS][3],
                   float* out_avg_confidence)
{
    if (!g_initialized || g_api == nullptr || g_session == nullptr ||
        rgb192 == nullptr || out_keypoints == nullptr) {
        return false;
    }

    void* inputData = nullptr;
    size_t inputBytes = 0;
    switch (g_inputKind) {
    case InputKind::Uint8Nhwc:
        inputData = const_cast<uint8_t*>(rgb192);
        inputBytes = kInputElements;
        break;
    case InputKind::Int32Nhwc:
        for (size_t i = 0; i < kInputElements; ++i) {
            g_int32Input[i] = static_cast<int32_t>(rgb192[i]);
        }
        inputData = g_int32Input.data();
        inputBytes = kInputElements * sizeof(int32_t);
        break;
    case InputKind::FloatNhwc:
        for (size_t i = 0; i < kInputElements; ++i) {
            g_floatInput[i] = static_cast<float>(rgb192[i]) / 255.0f;
        }
        inputData = g_floatInput.data();
        inputBytes = kInputElements * sizeof(float);
        break;
    case InputKind::FloatNchw:
        for (int64_t y = 0; y < kInputHeight; ++y) {
            for (int64_t x = 0; x < kInputWidth; ++x) {
                const size_t src = static_cast<size_t>((y * kInputWidth + x) * kInputChannels);
                for (int64_t c = 0; c < kInputChannels; ++c) {
                    const size_t dst = static_cast<size_t>(
                        (c * kInputHeight + y) * kInputWidth + x);
                    g_floatInput[dst] = static_cast<float>(rgb192[src + c]) / 255.0f;
                }
            }
        }
        inputData = g_floatInput.data();
        inputBytes = kInputElements * sizeof(float);
        break;
    default:
        return false;
    }

    const int64_t inputShapeNhwc[4] = {1, kInputHeight, kInputWidth, kInputChannels};
    const int64_t inputShapeNchw[4] = {1, kInputChannels, kInputHeight, kInputWidth};
    const int64_t* inputShape =
        (g_inputKind == InputKind::FloatNchw) ? inputShapeNchw : inputShapeNhwc;
    OrtValue* inputTensor = nullptr;
    OrtValue* outputTensor = nullptr;
    const char* inputNames[1] = {g_inputName};
    const char* outputNames[1] = {g_outputName};
    const OrtValue* inputValues[1] = {nullptr};

    if (!StatusOk(g_api->CreateTensorWithDataAsOrtValue(
                      g_memoryInfo, inputData, inputBytes, inputShape, 4,
                      g_inputType, &inputTensor),
                  L"CreateTensorWithDataAsOrtValue")) {
        return false;
    }

    inputValues[0] = inputTensor;
    OrtStatus* runStatus = g_api->Run(g_session, nullptr, inputNames, inputValues, 1,
                                      outputNames, 1, &outputTensor);
    bool ok = ErrorFromOrtStatus(runStatus, L"Run");
    if (ok) {
        float* raw = nullptr;
        if (StatusOk(g_api->GetTensorMutableData(outputTensor, reinterpret_cast<void**>(&raw)),
                     L"GetTensorMutableData") && raw != nullptr) {
            // MoveNet 输出布局为 [y, x, score]，坐标归一化到 [0,1]。
            std::memcpy(out_keypoints, raw, kOutputFloats * sizeof(float));
            for (size_t i = 0; i < kOutputFloats; ++i) {
                if (!std::isfinite(raw[i])) { ok = false; break; }
            }
            if (out_avg_confidence != nullptr) {
                float sum = 0.0f;
                for (int i = 0; i < EG_INFERENCE_KEYPOINTS; ++i) {
                    sum += out_keypoints[i][2];
                }
                *out_avg_confidence = sum / static_cast<float>(EG_INFERENCE_KEYPOINTS);
            }
        } else {
            ok = false;
        }
    }

    if (outputTensor != nullptr) {
        g_api->ReleaseValue(outputTensor);
    }
    g_api->ReleaseValue(inputTensor);
    return ok;
}

#endif // ENABLE_ONNX_MOCK
