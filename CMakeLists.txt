cmake_minimum_required(VERSION 3.20)
project(QQMemorySync LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static CRT (/MT) so the compiled DLL has zero VCRUNTIME140.dll runtime dependency issues
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(QQMemorySync SHARED
    src/QQMemorySyncPlugin.cpp
    include/PluginInterface.h
)

target_include_directories(QQMemorySync PRIVATE include)
target_compile_definitions(QQMemorySync PRIVATE UNICODE _UNICODE)

if(MSVC)
    target_compile_options(QQMemorySync PRIVATE /utf-8 /W4)
endif()

target_link_libraries(QQMemorySync PRIVATE user32 gdi32 shell32 advapi32)
