cmake_minimum_required(VERSION 3.16)
cmake_policy(SET CMP0091 NEW)
project(more_keyboard LANGUAGES CXX)

# Static runtime: the input method is loaded into programs of all kinds.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(mk_core STATIC
  core/src/engine.cpp
  core/src/german.cpp
  core/src/lm.cpp
  core/src/pinyin.cpp
  core/src/session.cpp
  core/src/shuangpin.cpp
  core/src/sync.cpp
  core/src/image_transfer.cpp
  core/src/group.cpp
  core/src/user_words.cpp
)
target_include_directories(mk_core
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/core/include
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/core/src
)

add_executable(mk_demo core/tools/mk_demo.cpp)
target_link_libraries(mk_demo PRIVATE mk_core)

if(MSVC)
  target_compile_options(mk_core PRIVATE /W4 /utf-8 /permissive-)
  target_compile_options(mk_demo PRIVATE /W4 /utf-8 /permissive-)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/core/tests/CMakeLists.txt")
  enable_testing()
  add_subdirectory(core/tests)
endif()

if(WIN32)
  add_subdirectory(windows)
endif()
