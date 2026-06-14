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
