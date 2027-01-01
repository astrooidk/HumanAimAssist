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

  add_executable(AimTrainer WIN32 src/win_main.cpp src/win_runtime.cpp
    src/ui_theme.cpp src/ui_widgets.cpp)
  target_include_directories(AimTrainer PRIVATE "${ONNXRUNTIME_INCLUDE_DIR}")
  target_link_libraries(AimTrainer PRIVATE aimtrainer_core "${ONNXRUNTIME_LIBRARY}"
    comdlg32 gdiplus d3d11 dxgi setupapi hid)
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
