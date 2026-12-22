set(MK_VERSION "dev" CACHE STRING "Version shown in the settings and in mk_server.exe")

add_library(mk_ipc STATIC ipc/protocol.cpp ipc/client.cpp ipc/server.cpp)
target_include_directories(mk_ipc PUBLIC ipc)
target_link_libraries(mk_ipc PUBLIC mk_core PRIVATE advapi32)

add_executable(mk_server WIN32 server/main.cpp server/sync_app.cpp server/update.cpp server/mk_server.rc)
target_link_libraries(mk_server PRIVATE mk_ipc mk_sync_win)
target_compile_definitions(mk_server PRIVATE "MK_VERSION=\"${MK_VERSION}\"")
set_source_files_properties(server/mk_server.rc PROPERTIES COMPILE_DEFINITIONS "MK_VERSION=\"${MK_VERSION}\"")

add_executable(mk_ipc_test tests/ipc_test.cpp)
target_link_libraries(mk_ipc_test PRIVATE mk_ipc)
add_test(NAME ipc COMMAND mk_ipc_test)
set_tests_properties(ipc PROPERTIES TIMEOUT 60)

foreach(target mk_ipc mk_server mk_ipc_test)
  target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive-)
  endif()
endforeach()

add_library(mk_tsf_parts STATIC tsf/key_map.cpp tsf/candidate_view.cpp)
target_include_directories(mk_tsf_parts PUBLIC tsf)
target_link_libraries(mk_tsf_parts PUBLIC mk_core PRIVATE user32 gdi32)

# Loaded into other programs, so it must not depend on runtime DLLs.
add_library(more_keyboard MODULE
  tsf/dll.cpp tsf/registration.cpp tsf/text_service.cpp tsf/candidate_window.cpp
  tsf/more_keyboard.def tsf/more_keyboard.rc)
target_link_libraries(more_keyboard PRIVATE mk_tsf_parts mk_ipc
  user32 gdi32 ole32 oleaut32 advapi32 uuid dwmapi)

add_executable(mk_tsf_parts_test tests/tsf_parts_test.cpp)
target_link_libraries(mk_tsf_parts_test PRIVATE mk_tsf_parts user32 gdi32)
add_test(NAME tsf_parts COMMAND mk_tsf_parts_test)
set_tests_properties(tsf_parts PROPERTIES TIMEOUT 60)

# Loads the DLL as a program does; nothing is registered.
add_executable(mk_service_test tests/service_test.cpp)
target_link_libraries(mk_service_test PRIVATE mk_core mk_ipc user32 ole32 oleaut32 uuid)
add_dependencies(mk_service_test more_keyboard)
add_test(NAME service COMMAND mk_service_test $<TARGET_FILE:more_keyboard>)
set_tests_properties(service PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

foreach(target mk_tsf_parts more_keyboard mk_tsf_parts_test mk_service_test)
  target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive-)
  endif()
endforeach()

add_library(mk_sync_win STATIC
  sync/crypto_cng.cpp sync/device_store.cpp sync/clipboard.cpp sync/sync_node.cpp
  sync/image_codec.cpp
  sync/discovery.cpp sync/word_store.cpp)
target_include_directories(mk_sync_win PUBLIC sync)
target_link_libraries(mk_sync_win PUBLIC mk_core PRIVATE bcrypt crypt32 ws2_32 user32
  windowscodecs ole32 oleaut32 propsys)

add_executable(mk_sync_test tests/sync_test.cpp)
target_link_libraries(mk_sync_test PRIVATE mk_sync_win)
add_test(NAME sync COMMAND mk_sync_test)
set_tests_properties(sync PROPERTIES TIMEOUT 60)

# Uses 127.0.0.1 only and a clipboard of its own.
add_executable(mk_node_test tests/node_test.cpp)
target_link_libraries(mk_node_test PRIVATE mk_sync_win user32 ws2_32 ole32)
add_test(NAME node COMMAND mk_node_test)
set_tests_properties(node PROPERTIES TIMEOUT 120)

# Sends nothing. "mk_discovery_test --network" announces two devices for a moment.
add_executable(mk_discovery_test tests/discovery_test.cpp)
target_link_libraries(mk_discovery_test PRIVATE mk_sync_win ws2_32)
add_test(NAME discovery COMMAND mk_discovery_test)
set_tests_properties(discovery PROPERTIES TIMEOUT 60)

# Draws on a desktop of its own. Sync stays off.
add_executable(mk_sync_app_test tests/sync_app_test.cpp server/update.cpp)
target_link_libraries(mk_sync_app_test PRIVATE mk_sync_win user32 gdi32)
target_compile_definitions(mk_sync_app_test PRIVATE "MK_VERSION=\"${MK_VERSION}\"")
add_test(NAME sync_app COMMAND mk_sync_app_test)
set_tests_properties(sync_app PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

# Asks nothing of the network. "mk_update_test --network" downloads the latest release.
add_executable(mk_update_test tests/update_test.cpp server/update.cpp)
target_link_libraries(mk_update_test PRIVATE user32)
add_test(NAME update COMMAND mk_update_test)
set_tests_properties(update PROPERTIES TIMEOUT 60)

# The other side for the sync tests on Android, started by hand.
add_executable(mk_sync_peer tests/sync_peer.cpp)
target_link_libraries(mk_sync_peer PRIVATE mk_sync_win)

foreach(target mk_sync_win mk_sync_test mk_node_test mk_discovery_test mk_sync_app_test
               mk_sync_peer mk_update_test)
  target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive-)
  endif()
endforeach()
