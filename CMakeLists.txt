cmake_minimum_required(VERSION 3.20)
project(RobRun LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(RobRun WIN32 src/RobRun.cpp
    external/imgui/imgui.cpp external/imgui/imgui_draw.cpp
    external/imgui/imgui_tables.cpp external/imgui/imgui_widgets.cpp
    external/imgui/backends/imgui_impl_win32.cpp
    external/imgui/backends/imgui_impl_dx11.cpp)

target_include_directories(RobRun PRIVATE external/imgui external/imgui/backends)
target_link_libraries(RobRun PRIVATE d3d11 dxgi dwmapi d3dcompiler)
