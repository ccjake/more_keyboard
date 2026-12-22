cmake_minimum_required(VERSION 3.22)
project(morekeyboard LANGUAGES CXX)

# Only mk_core of the repository is built.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../.. ${CMAKE_CURRENT_BINARY_DIR}/repo EXCLUDE_FROM_ALL)

add_library(morekeyboard SHARED jni.cpp jni_sync.cpp jni_group.cpp jni_words.cpp jni_util.cpp)
target_compile_features(morekeyboard PRIVATE cxx_std_17)
target_compile_options(morekeyboard PRIVATE -Wall -Wextra -Werror -fvisibility=hidden)
target_link_libraries(morekeyboard PRIVATE mk_core android)
