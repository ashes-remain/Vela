cmake_minimum_required(VERSION 3.20)
project(Vela VERSION 0.1.0 LANGUAGES C CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "Vela is built with MSVC (Visual Studio 2022 or newer) for x64 Windows.")
endif()

# Static CRT: Vela.dll needs no Visual C++ runtime on the target machine.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(minhook STATIC
    third_party/minhook/src/buffer.c
    third_party/minhook/src/hook.c
    third_party/minhook/src/trampoline.c
    third_party/minhook/src/hde/hde32.c
    third_party/minhook/src/hde/hde64.c
)
target_include_directories(minhook PUBLIC third_party/minhook/include)

add_library(Vela SHARED
    src/dllmain.cpp
    src/engine.cpp
    src/guard.cpp
    src/util.cpp
    src/Vela.def
    src/Vela.rc
)
target_compile_definitions(Vela PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)
target_compile_options(Vela PRIVATE /W4 /permissive- /utf-8 /wd4100)
target_link_libraries(Vela PRIVATE minhook comctl32 uxtheme dwmapi user32 gdi32 advapi32 ole32 uuid)
set_target_properties(Vela PROPERTIES OUTPUT_NAME "Vela")
