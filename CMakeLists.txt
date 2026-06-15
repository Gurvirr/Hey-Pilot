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

# ---------------------------------------------------------------------------
# Vendored sherpa-onnx prebuilt. Defaults to the CPU (win-x64 shared) build.
# Override with -DSHERPA_DIR=<path-to-cuda-build> to build against the CUDA build.
# See scripts/fetch_deps.ps1 to (re)download.
# ---------------------------------------------------------------------------
set(SHERPA_DIR "${CMAKE_SOURCE_DIR}/third_party/sherpa-onnx-v1.13.2-win-x64-shared-MD-Release"
    CACHE PATH "Path to the sherpa-onnx prebuilt package")
message(STATUS "Pilot: using sherpa-onnx at ${SHERPA_DIR}")

# All runtime DLLs shipped with this sherpa build (CPU build has ~4; the CUDA
# build adds onnxruntime_providers_cuda/tensorrt etc.). Globbed so both work.
file(GLOB SHERPA_DLLS "${SHERPA_DIR}/lib/*.dll")

# Attach sherpa-onnx include/lib to a target and copy its runtime DLLs.
function(pilot_link_sherpa target)
    target_include_directories(${target} SYSTEM PRIVATE "${SHERPA_DIR}/include")
    target_link_libraries(${target} PRIVATE
        "${SHERPA_DIR}/lib/sherpa-onnx-cxx-api.lib"
        "${SHERPA_DIR}/lib/sherpa-onnx-c-api.lib")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${SHERPA_DLLS}
            "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
endfunction()

# --- pilot_audio: WASAPI capture + ring demo (no sherpa) -------------------
add_executable(pilot_audio src/main.cpp src/audio/wasapi_capture.cpp)
target_include_directories(pilot_audio PRIVATE src)
target_link_libraries(pilot_audio PRIVATE ole32 avrt)

# --- pilot_wake: wake-word demo --------------------------------------------
add_executable(pilot_wake
    src/wake_main.cpp
    src/audio/wasapi_capture.cpp
    src/wake/sherpa_kws.cpp)
target_include_directories(pilot_wake PRIVATE src)
target_link_libraries(pilot_wake PRIVATE ole32 avrt)
pilot_link_sherpa(pilot_wake)

# --- pilot_listen: capture + wake + VAD + PTT ingestion --------------------
add_executable(pilot_listen
    src/listen_main.cpp
    src/audio/wasapi_capture.cpp
    src/wake/sherpa_kws.cpp
    src/vad/silero_vad.cpp
    src/input/ptt_hook.cpp
    src/stt/parakeet.cpp
    src/action/os_driver.cpp
    src/action/router.cpp
    src/llm/gemini_backend.cpp
    src/llm/groq_backend.cpp
    src/llm/orchestrator.cpp
    src/tts/kokoro_tts.cpp)
target_include_directories(pilot_listen PRIVATE src)
target_link_libraries(pilot_listen PRIVATE ole32 avrt user32 shell32 windowscodecs winmm)
pilot_link_sherpa(pilot_listen)

# --- pilot_transcribe: Parakeet STT demo -----------------------------------
add_executable(pilot_transcribe
    src/transcribe_main.cpp
    src/stt/parakeet.cpp)
target_include_directories(pilot_transcribe PRIVATE src)
pilot_link_sherpa(pilot_transcribe)

# --- pilot_act: command router + native OS driver demo (no sherpa) ----------
add_executable(pilot_act
    src/act_main.cpp
    src/action/router.cpp
    src/action/os_driver.cpp)
target_include_directories(pilot_act PRIVATE src)
target_link_libraries(pilot_act PRIVATE user32 shell32)
