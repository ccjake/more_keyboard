add_executable(mk_tests engine_test.cpp)
target_link_libraries(mk_tests PRIVATE mk_core)
add_test(NAME engine COMMAND mk_tests "${CMAKE_SOURCE_DIR}/data/sample")
set_tests_properties(engine PROPERTIES TIMEOUT 60)

add_executable(mk_session_test session_test.cpp)
target_link_libraries(mk_session_test PRIVATE mk_core)
add_test(NAME session COMMAND mk_session_test)
set_tests_properties(session PROPERTIES TIMEOUT 60)

add_executable(mk_dict_test dict_test.cpp)
target_link_libraries(mk_dict_test PRIVATE mk_core)
add_test(NAME dictionaries COMMAND mk_dict_test "${CMAKE_SOURCE_DIR}/data/dict")
set_tests_properties(dictionaries PROPERTIES TIMEOUT 60)

add_executable(mk_words_test words_test.cpp)
target_link_libraries(mk_words_test PRIVATE mk_core)
add_test(NAME words COMMAND mk_words_test "${CMAKE_SOURCE_DIR}/data/sample")
set_tests_properties(words PROPERTIES TIMEOUT 120)

# Timing is only meaningful in a release build on an idle machine, so this is
# run by hand and is not part of ctest.
add_executable(mk_bench engine_bench.cpp)
target_link_libraries(mk_bench PRIVATE mk_core)

if(MSVC)
  target_compile_options(mk_tests PRIVATE /W4 /utf-8 /permissive-)
  target_compile_options(mk_session_test PRIVATE /W4 /utf-8 /permissive-)
  target_compile_options(mk_dict_test PRIVATE /W4 /utf-8 /permissive-)
  target_compile_options(mk_bench PRIVATE /W4 /utf-8 /permissive-)
  target_compile_options(mk_words_test PRIVATE /W4 /utf-8 /permissive-)
endif()
