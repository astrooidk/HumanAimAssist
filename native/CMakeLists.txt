cmake_minimum_required(VERSION 3.21)
project(AimTrainer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)

add_library(aimtrainer_core src/core.cpp src/runtime.cpp)
target_include_directories(aimtrainer_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
  target_compile_options(aimtrainer_core PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(aimtrainer_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(WIN32)
  set(ONNXRUNTIME_ROOT "" CACHE PATH "Root directory of the ONNX Runtime CPU package")
  find_path(ONNXRUNTIME_INCLUDE_DIR onnxruntime_cxx_api.h
    HINTS "${ONNXRUNTIME_ROOT}/include" REQUIRED)
  find_library(ONNXRUNTIME_LIBRARY onnxruntime
    HINTS "${ONNXRUNTIME_ROOT}/lib" REQUIRED)

  set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
  add_library(host_imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_dx11.cpp")
  target_include_directories(host_imgui PUBLIC "${IMGUI_DIR}" "${IMGUI_DIR}/backends")
  target_compile_definitions(host_imgui PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    target_compile_options(host_imgui PRIVATE /utf-8 /W3)
  endif()

  set(IMKIT_SOURCE_DIR "" CACHE PATH "Root directory of the imgui-modern-kit 4.3 source package")
  if(NOT EXISTS "${IMKIT_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "IMKIT_SOURCE_DIR must point at the extracted imgui-modern-kit 4.3 source tree.")
  endif()
  set(IMKIT_IMGUI_TARGET host_imgui CACHE STRING "" FORCE)
  set(IMKIT_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
  set(IMKIT_BUILD_DESIGN_GALLERY OFF CACHE BOOL "" FORCE)
  set(IMKIT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(IMKIT_BUILD_WINDOW_FRAME_WIN32 OFF CACHE BOOL "" FORCE)
  add_subdirectory("${IMKIT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/imkit" EXCLUDE_FROM_ALL)

  add_executable(AimTrainer WIN32 src/win_main.cpp src/win_runtime.cpp)
  target_include_directories(AimTrainer PRIVATE "${ONNXRUNTIME_INCLUDE_DIR}")
  target_link_libraries(AimTrainer PRIVATE aimtrainer_core "${ONNXRUNTIME_LIBRARY}" imkit::imkit host_imgui
    comdlg32 d3d11 dxgi d3dcompiler setupapi hid windowscodecs dwmapi)
  target_compile_definitions(AimTrainer PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  if(MSVC)
    target_compile_options(AimTrainer PRIVATE /W4 /permissive- /utf-8)
    target_link_options(AimTrainer PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
  endif()
endif()

if(BUILD_TESTING)
  add_executable(aimtrainer_core_tests tests/core_tests.cpp)
  target_link_libraries(aimtrainer_core_tests PRIVATE aimtrainer_core)
  add_test(NAME aimtrainer_core_tests COMMAND aimtrainer_core_tests)

  add_executable(aimtrainer_runtime_tests tests/runtime_tests.cpp)
  target_link_libraries(aimtrainer_runtime_tests PRIVATE aimtrainer_core)
  add_test(NAME aimtrainer_runtime_tests COMMAND aimtrainer_runtime_tests)
endif()
