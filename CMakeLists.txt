cmake_minimum_required(VERSION 3.20)

project(EdgeGlow
    VERSION 1.3.3
    DESCRIPTION "Windows native ambient edge-glow sedentary reminder"
    LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC: /MT (and /MTd for Debug) via the canonical CMake runtime property.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(ENABLE_ONNX_MOCK
       "Development build: compile with simulated pose keypoints (NOT for release)"
       OFF)

add_executable(EdgeGlow WIN32
    src/main.cpp
    src/camera_mf.cpp
    src/inference.cpp
    src/overlay_win32.cpp
    src/tray_win32.cpp
    src/tray_menu.cpp
    src/status_window.cpp
    src/update_check.cpp
    src/diagnostics.cpp
    src/config.c
    src/presence.c
    src/posture.c
    src/fatigue_fsm.c
    src/fatigue_state.cpp
    src/work_stats.c
    src/logger/logger.cpp
    src/overlay_math.cpp
    src/debug_dump.c
    src/preview_window.cpp
    src/donation_window.cpp
    src/localization.h
    src/video_convert.cpp
    src/resource.rc
)

set_target_properties(EdgeGlow PROPERTIES
    WIN32_EXECUTABLE TRUE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

# 确保图标/版本头文件变化时重新编译资源，避免发布包沿用旧图标。
set_source_files_properties(src/resource.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/edgeglow.ico;${CMAKE_CURRENT_SOURCE_DIR}/src/version.h")
if(MINGW)
    # GNU windres 默认按本地代码页解析源码，显式按 UTF-8 读取中文版本资源。
    set_source_files_properties(src/resource.rc PROPERTIES COMPILE_FLAGS "--codepage=65001")
endif()

target_include_directories(EdgeGlow PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)

target_compile_definitions(EdgeGlow PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    # Release/RelWithDebInfo keep /O2; Debug uses /Od /Zi for source-level stepping.
    target_compile_options(EdgeGlow PRIVATE
        $<$<CONFIG:Debug>:/Od>
        $<$<CONFIG:Debug>:/Zi>
        $<$<NOT:$<CONFIG:Debug>>:/O2>
        /W4 /permissive- /utf-8 /MP)
else()
    # MinGW-w64 path is kept only for local syntax/build validation.
    target_compile_options(EdgeGlow PRIVATE
        $<$<CONFIG:Debug>:-O0>
        $<$<CONFIG:Debug>:-g>
        $<$<NOT:$<CONFIG:Debug>>:-O2>
        -Wall -Wextra -Wno-unused-parameter
        -finput-charset=UTF-8 -fexec-charset=UTF-8)
    target_link_options(EdgeGlow PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# GCC 9 (MinGW-w64 9.5) miscompiles fatigue_fsm.c when its static helpers are
# inlined into the update path at -O1/-O2 with C++ callers: reads of struct
# fields after a pointer write get optimised away and the recovery decay is
# silently dropped. Keep this translation unit un-inlined on GCC; MSVC is
# unaffected.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set_source_files_properties(src/fatigue_fsm.c PROPERTIES COMPILE_OPTIONS "-fno-inline")
endif()

# Win32 system libraries required by Media Foundation, GDI+, tray and session APIs.
target_link_libraries(EdgeGlow PRIVATE
    mf mfplat mfreadwrite mfuuid
    gdiplus wtsapi32 shell32 user32 gdi32
    ole32 oleaut32 uuid winhttp
)

set(EDGEGLOW_ONNX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime")

if(ENABLE_ONNX_MOCK)
    target_compile_definitions(EdgeGlow PRIVATE ENABLE_ONNX_MOCK=1)
    message(STATUS "EdgeGlow: ONNX mock keypoints enabled (no OrtSession will be created)")
else()
    if(NOT EXISTS "${EDGEGLOW_ONNX_ROOT}/include/onnxruntime_c_api.h")
        message(FATAL_ERROR
            "ONNX Runtime C header not found at ${EDGEGLOW_ONNX_ROOT}/include/onnxruntime_c_api.h. "
            "Place the SDK there or reconfigure with -DENABLE_ONNX_MOCK=ON.")
    endif()

    if(MSVC)
        set(EDGEGLOW_ONNX_IMPORT_LIB "${EDGEGLOW_ONNX_ROOT}/lib/onnxruntime.lib")
    else()
        # MinGW can link the MSVC COFF import library (C API symbols only).
        set(EDGEGLOW_ONNX_IMPORT_LIB "${EDGEGLOW_ONNX_ROOT}/lib/onnxruntime.lib")
        if(NOT EXISTS "${EDGEGLOW_ONNX_IMPORT_LIB}")
            set(EDGEGLOW_ONNX_IMPORT_LIB "${EDGEGLOW_ONNX_ROOT}/lib/libonnxruntime.dll.a")
        endif()
    endif()

    if(NOT EXISTS "${EDGEGLOW_ONNX_IMPORT_LIB}")
        message(FATAL_ERROR
            "ONNX Runtime import library not found: ${EDGEGLOW_ONNX_IMPORT_LIB}")
    endif()

    target_include_directories(EdgeGlow PRIVATE "${EDGEGLOW_ONNX_ROOT}/include")
    target_link_libraries(EdgeGlow PRIVATE "${EDGEGLOW_ONNX_IMPORT_LIB}")

    file(GLOB EDGEGLOW_ONNX_RUNTIME_DLLS "${EDGEGLOW_ONNX_ROOT}/lib/*.dll")
    foreach(edgeglow_dll IN LISTS EDGEGLOW_ONNX_RUNTIME_DLLS)
        add_custom_command(TARGET EdgeGlow POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${edgeglow_dll}" "$<TARGET_FILE_DIR:EdgeGlow>/")
    endforeach()
endif()

set(EDGEGLOW_MODEL "${CMAKE_CURRENT_SOURCE_DIR}/models/movenet_lightning.onnx")
if(EXISTS "${EDGEGLOW_MODEL}")
    add_custom_command(TARGET EdgeGlow POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:EdgeGlow>/models"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${EDGEGLOW_MODEL}" "$<TARGET_FILE_DIR:EdgeGlow>/models/movenet_lightning.onnx")
endif()

set(EDGEGLOW_DONATION_QR "${CMAKE_CURRENT_SOURCE_DIR}/assets/wechat-donate.jpg")
if(EXISTS "${EDGEGLOW_DONATION_QR}")
    add_custom_command(TARGET EdgeGlow POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:EdgeGlow>/assets"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${EDGEGLOW_DONATION_QR}" "$<TARGET_FILE_DIR:EdgeGlow>/assets/wechat-donate.jpg")
endif()

option(EDGEGLOW_BUILD_TESTS "Build EdgeGlow unit tests" ON)
option(EDGEGLOW_ENABLE_COVERAGE "Enable gcov coverage instrumentation for unit tests" OFF)

if(EDGEGLOW_BUILD_TESTS)
    enable_testing()

    add_executable(EdgeGlowTests
        tests/test_main.cpp
        tests/test_helpers.cpp
        tests/test_stubs.cpp
        tests/test_fatigue_fsm.cpp
        tests/test_video_convert.cpp
        tests/test_overlay_math.cpp
        tests/test_config.cpp
        tests/test_logger.cpp
        tests/test_diagnostics.cpp
        tests/test_fatigue_state.cpp
        tests/test_work_stats.cpp
        tests/test_camera_quality.cpp
        tests/test_debug_dump.cpp
        tests/test_update.cpp
        src/presence.c
        src/posture.c
        src/fatigue_fsm.c
        src/fatigue_state.cpp
        src/work_stats.c
        src/config.c
        src/logger/logger.cpp
        src/diagnostics.cpp
        src/video_convert.cpp
        src/overlay_math.cpp
        src/debug_dump.c
        src/update_check.cpp
    )

    set_target_properties(EdgeGlowTests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )

    target_include_directories(EdgeGlowTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    )

    target_compile_definitions(EdgeGlowTests PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )

    if(ENABLE_ONNX_MOCK)
        target_compile_definitions(EdgeGlowTests PRIVATE ENABLE_ONNX_MOCK=1)
    endif()

    if(MSVC)
        target_compile_options(EdgeGlowTests PRIVATE
            $<$<CONFIG:Debug>:/Od>
            $<$<CONFIG:Debug>:/Zi>
            $<$<NOT:$<CONFIG:Debug>>:/O2>
            /W4 /permissive- /utf-8 /MP)
    else()
        target_compile_options(EdgeGlowTests PRIVATE
            $<$<CONFIG:Debug>:-O0>
            $<$<CONFIG:Debug>:-g>
            $<$<NOT:$<CONFIG:Debug>>:-O2>
            -Wall -Wextra -Wno-unused-parameter
            -finput-charset=UTF-8 -fexec-charset=UTF-8)
        target_link_options(EdgeGlowTests PRIVATE -static -static-libgcc -static-libstdc++)
    endif()

    if(EDGEGLOW_ENABLE_COVERAGE AND NOT MSVC)
        target_compile_options(EdgeGlowTests PRIVATE --coverage -O0 -g)
        target_link_options(EdgeGlowTests PRIVATE --coverage)
    endif()

    target_link_libraries(EdgeGlowTests PRIVATE user32 shell32 winhttp)

    add_test(NAME EdgeGlowTests COMMAND EdgeGlowTests)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND)
    find_program(EDGEGLOW_PYTHON NAMES python python3 py)
    set(Python3_EXECUTABLE "${EDGEGLOW_PYTHON}")
endif()
if(Python3_EXECUTABLE)
    get_filename_component(EDGEGLOW_COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    add_custom_target(edgeglow-package
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/package.py"
                --bin-dir "$<TARGET_FILE_DIR:EdgeGlow>"
                --mingw-bin "${EDGEGLOW_COMPILER_DIR}"
                --out "${CMAKE_CURRENT_SOURCE_DIR}/dist/EdgeGlow-Setup-${PROJECT_VERSION}.exe"
        DEPENDS EdgeGlow
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Building native Windows EdgeGlow setup executable")
else()
    message(STATUS "EdgeGlow: Python not found; 'edgeglow-package' target unavailable")
endif()
