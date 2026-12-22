// Minimal ONNX Runtime C API probe used to verify a model's input/output
// contract before wiring it into EdgeGlow. Build with:
//   g++ -std=c++17 -I<repo>/third_party/onnxruntime/include tools/model_probe.cpp \
//       <repo>/third_party/onnxruntime/lib/onnxruntime.lib -o tools/model_probe.exe
#include <onnxruntime_c_api.h>

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

namespace {

const OrtApi* g_api = nullptr;

void Fail(const char* message)
{
    std::fprintf(stderr, "model_probe: %s\n", message);
    std::exit(1);
}

void Check(OrtStatus* status, const char* what)
{
    if (status == nullptr) {
        return;
    }
    if (g_api == nullptr) {
        Fail("ORT API unavailable");
    }
    std::fprintf(stderr, "model_probe: %s failed: %s\n", what, g_api->GetErrorMessage(status));
    g_api->ReleaseStatus(status);
    std::exit(1);
}

std::wstring ToWide(const char* text)
{
    const int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    std::wstring result(static_cast<size_t>(length > 0 ? length - 1 : 0), L'\0');
    if (length > 1) {
        MultiByteToWideChar(CP_UTF8, 0, text, -1, &result[0], length);
    }
    return result;
}

void PrintTypeInfo(const OrtTypeInfo* info, const char* label)
{
    const OrtTensorTypeAndShapeInfo* tensor = nullptr;
    Check(g_api->CastTypeInfoToTensorInfo(info, &tensor), "CastTypeInfoToTensorInfo");
    if (tensor == nullptr) {
        std::printf("%s: not a tensor\n", label);
        return;
    }
    ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    Check(g_api->GetTensorElementType(tensor, &type), "GetTensorElementType");
    size_t rank = 0;
    Check(g_api->GetDimensionsCount(tensor, &rank), "GetDimensionsCount");
    std::vector<int64_t> dims(rank);
    if (rank > 0) {
        Check(g_api->GetDimensions(tensor, dims.data(), rank), "GetDimensions");
    }
    std::printf("%s: elemType=%d shape=[", label, static_cast<int>(type));
    for (size_t i = 0; i < rank; ++i) {
        std::printf("%s%lld", i == 0 ? "" : ",", static_cast<long long>(dims[i]));
    }
    std::printf("]\n");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: model_probe <model.onnx>\n");
        return 2;
    }

    g_api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (g_api == nullptr) {
        Fail("OrtGetApiBase()->GetApi");
    }

    OrtEnv* env = nullptr;
    OrtSessionOptions* options = nullptr;
    OrtSession* session = nullptr;
    Check(g_api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "model_probe", &env), "CreateEnv");
    Check(g_api->CreateSessionOptions(&options), "CreateSessionOptions");

    const std::wstring path = ToWide(argv[1]);
    Check(g_api->CreateSession(env, path.c_str(), options, &session), "CreateSession");
    std::printf("model loaded: %s\n", argv[1]);

    size_t inputCount = 0;
    size_t outputCount = 0;
    Check(g_api->SessionGetInputCount(session, &inputCount), "SessionGetInputCount");
    Check(g_api->SessionGetOutputCount(session, &outputCount), "SessionGetOutputCount");
    std::printf("inputs=%llu outputs=%llu\n", static_cast<unsigned long long>(inputCount),
                static_cast<unsigned long long>(outputCount));

    std::vector<char*> inputNames(inputCount, nullptr);
    std::vector<char*> outputNames(outputCount, nullptr);
    OrtAllocator* allocator = nullptr;
    Check(g_api->GetAllocatorWithDefaultOptions(&allocator), "GetAllocatorWithDefaultOptions");
    for (size_t i = 0; i < inputCount; ++i) {
        Check(g_api->SessionGetInputName(session, i, allocator, &inputNames[i]),
              "SessionGetInputName");
        OrtTypeInfo* info = nullptr;
        Check(g_api->SessionGetInputTypeInfo(session, i, &info), "SessionGetInputTypeInfo");
        std::printf("input[%llu] name=%s ", static_cast<unsigned long long>(i), inputNames[i]);
        PrintTypeInfo(info, "meta");
        g_api->ReleaseTypeInfo(info);
    }
    for (size_t i = 0; i < outputCount; ++i) {
        Check(g_api->SessionGetOutputName(session, i, allocator, &outputNames[i]),
              "SessionGetOutputName");
        OrtTypeInfo* info = nullptr;
        Check(g_api->SessionGetOutputTypeInfo(session, i, &info), "SessionGetOutputTypeInfo");
        std::printf("output[%llu] name=%s ", static_cast<unsigned long long>(i), outputNames[i]);
        PrintTypeInfo(info, "meta");
        g_api->ReleaseTypeInfo(info);
    }

    if (inputCount == 1 && outputCount == 1) {
        OrtTypeInfo* info = nullptr;
        Check(g_api->SessionGetInputTypeInfo(session, 0, &info), "input type for dummy run");
        const OrtTensorTypeAndShapeInfo* tensor = nullptr;
        Check(g_api->CastTypeInfoToTensorInfo(info, &tensor), "CastTypeInfoToTensorInfo");
        ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        Check(g_api->GetTensorElementType(tensor, &type), "GetTensorElementType");
        size_t rank = 0;
        Check(g_api->GetDimensionsCount(tensor, &rank), "GetDimensionsCount");
        std::vector<int64_t> dims(rank);
        if (rank > 0) {
            Check(g_api->GetDimensions(tensor, dims.data(), rank), "GetDimensions");
        }
        size_t elements = 1;
        for (int64_t dim : dims) {
            if (dim > 0) {
                elements *= static_cast<size_t>(dim);
            }
        }
        g_api->ReleaseTypeInfo(info);

        OrtMemoryInfo* memoryInfo = nullptr;
        Check(g_api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memoryInfo),
              "CreateCpuMemoryInfo");
        std::vector<uint8_t> bytes;
        std::vector<int32_t> ints;
        std::vector<float> floats;
        void* data = nullptr;
        size_t itemSize = 0;
        if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8) {
            bytes.assign(elements, 128u);
            data = bytes.data();
            itemSize = 1;
        } else if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32) {
            ints.assign(elements, 128);
            data = ints.data();
            itemSize = 4;
        } else if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            floats.assign(elements, 0.5f);
            data = floats.data();
            itemSize = 4;
        } else {
            std::printf("dummy run skipped: unsupported input type %d\n", static_cast<int>(type));
        }
        if (data != nullptr) {
            OrtValue* input = nullptr;
            OrtValue* output = nullptr;
            Check(g_api->CreateTensorWithDataAsOrtValue(
                      memoryInfo, data,
                      elements * itemSize,
                      dims.data(), rank, type, &input), "CreateTensorWithDataAsOrtValue");
            const OrtValue* inputs[1] = {input};
            Check(g_api->Run(session, nullptr, inputNames.data(), inputs, 1,
                             outputNames.data(), 1, &output), "Run");
            float* result = nullptr;
            Check(g_api->GetTensorMutableData(output, reinterpret_cast<void**>(&result)),
                  "GetTensorMutableData");
            std::printf("dummy output first 12:");
            for (int i = 0; i < 12; ++i) {
                std::printf(" %.5f", result[i]);
            }
            std::printf("\n");
            g_api->ReleaseValue(output);
            g_api->ReleaseValue(input);
        }
        g_api->ReleaseMemoryInfo(memoryInfo);
    }

    for (char* name : inputNames) {
        if (name != nullptr) {
            allocator->Free(allocator, name);
        }
    }
    for (char* name : outputNames) {
        if (name != nullptr) {
            allocator->Free(allocator, name);
        }
    }
    g_api->ReleaseSession(session);
    g_api->ReleaseSessionOptions(options);
    g_api->ReleaseEnv(env);
    return 0;
}
