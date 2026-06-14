cmake_minimum_required(VERSION 3.21)
project(pilot LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(MSVC)
    add_compile_options(/W4 /permissive- /EHsc)
    add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

add_executable(pilot_audio
    src/main.cpp
    src/audio/wasapi_capture.cpp
)

target_include_directories(pilot_audio PRIVATE src)

if(WIN32)
    # ole32  : COM (CoInitialize, CoCreateInstance)
    # avrt   : MMCSS (AvSetMmThreadCharacteristics)
    target_link_libraries(pilot_audio PRIVATE ole32 avrt)
endif()

# ---------------------------------------------------------------------------
# Vendored sherpa-onnx prebuilt (win-x64, shared, /MD Release).
# See scripts/fetch_deps.ps1 to (re)download.
# ---------------------------------------------------------------------------
set(SHERPA_DIR "${CMAKE_SOURCE_DIR}/third_party/sherpa-onnx-v1.13.2-win-x64-shared-MD-Release")

add_executable(pilot_wake
    src/wake_main.cpp
    src/audio/wasapi_capture.cpp
    src/wake/sherpa_kws.cpp
)

target_include_directories(pilot_wake PRIVATE src)
target_include_directories(pilot_wake SYSTEM PRIVATE "${SHERPA_DIR}/include")

if(WIN32)
    target_link_libraries(pilot_wake PRIVATE
        ole32 avrt
        "${SHERPA_DIR}/lib/sherpa-onnx-cxx-api.lib"
        "${SHERPA_DIR}/lib/sherpa-onnx-c-api.lib"
    )

    # Copy the sherpa-onnx + onnxruntime DLLs next to the executable so it runs.
    add_custom_command(TARGET pilot_wake POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SHERPA_DIR}/lib/sherpa-onnx-cxx-api.dll"
            "${SHERPA_DIR}/lib/sherpa-onnx-c-api.dll"
            "${SHERPA_DIR}/lib/onnxruntime.dll"
            "${SHERPA_DIR}/lib/onnxruntime_providers_shared.dll"
            "$<TARGET_FILE_DIR:pilot_wake>"
        VERBATIM)
endif()

# ---------------------------------------------------------------------------
# pilot_listen: full ingestion pipeline (capture + wake + VAD + PTT)
# ---------------------------------------------------------------------------
add_executable(pilot_listen
    src/listen_main.cpp
    src/audio/wasapi_capture.cpp
    src/wake/sherpa_kws.cpp
    src/vad/silero_vad.cpp
    src/input/ptt_hook.cpp
)

target_include_directories(pilot_listen PRIVATE src)
target_include_directories(pilot_listen SYSTEM PRIVATE "${SHERPA_DIR}/include")

if(WIN32)
    target_link_libraries(pilot_listen PRIVATE
        ole32 avrt user32
        "${SHERPA_DIR}/lib/sherpa-onnx-cxx-api.lib"
        "${SHERPA_DIR}/lib/sherpa-onnx-c-api.lib"
    )

    add_custom_command(TARGET pilot_listen POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SHERPA_DIR}/lib/sherpa-onnx-cxx-api.dll"
            "${SHERPA_DIR}/lib/sherpa-onnx-c-api.dll"
            "${SHERPA_DIR}/lib/onnxruntime.dll"
            "${SHERPA_DIR}/lib/onnxruntime_providers_shared.dll"
            "$<TARGET_FILE_DIR:pilot_listen>"
        VERBATIM)
endif()
