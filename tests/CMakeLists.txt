set(NOVA_HEN_TESTS common jobs profiles services bridge security transport files_klog stuck_drive disk_space remote_play)
foreach(t ${NOVA_HEN_TESTS})
  add_executable(test_${t} test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE nova_hen_platform_host)
  target_compile_definitions(test_${t} PRIVATE NOVA_HEN_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  nova_hen_warnings(test_${t})
  add_test(NAME ${t} COMMAND test_${t})
endforeach()
target_link_libraries(test_stuck_drive PRIVATE ${CMAKE_DL_LIBS})  # dlsym
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(test_stuck_drive PRIVATE -O0)  # in any build type: it defines calls that an optimised build may replace
endif()
target_compile_definitions(test_bridge PRIVATE NOVA_HEN_ANNOUNCED="${NOVA_HEN_ANNOUNCED}")

# Real nova::client <-> real Bridge over loopback TCP. Skipped (with a clear
# message) when nova-sdk does not provide the client target.
add_executable(test_integration_sdk test_integration_sdk.cpp)
target_link_libraries(test_integration_sdk PRIVATE nova_hen_platform_host)
target_compile_definitions(test_integration_sdk PRIVATE NOVA_HEN_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
if(TARGET nova::client)
  target_link_libraries(test_integration_sdk PRIVATE nova::client)
  target_compile_definitions(test_integration_sdk PRIVATE NOVA_HEN_HAVE_SDK_CLIENT=1)
endif()
add_test(NAME integration_sdk COMMAND test_integration_sdk)
set_tests_properties(integration_sdk PROPERTIES SKIP_RETURN_CODE 77)

# Two apps on one nova-bridge-host, also when another build replaces it: the same program that announces another number.
add_executable(nova-bridge-host-next ${PROJECT_SOURCE_DIR}/source/main/nova_bridge_host.cpp
                                     ${PROJECT_SOURCE_DIR}/source/bridge/server/bridge.cpp)
target_link_libraries(nova-bridge-host-next PRIVATE nova_hen_platform_host)
target_compile_definitions(nova-bridge-host-next PRIVATE NOVA_HEN_ANNOUNCED="${PROJECT_VERSION}-dev.99")
nova_hen_warnings(nova-bridge-host-next)
add_executable(test_two_apps test_two_apps.cpp)
target_link_libraries(test_two_apps PRIVATE nova_hen_platform_host)
target_compile_definitions(test_two_apps PRIVATE NOVA_HEN_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
                           NOVA_BRIDGE_HOST="$<TARGET_FILE:nova-bridge-host>"
                           NOVA_BRIDGE_HOST_NEXT="$<TARGET_FILE:nova-bridge-host-next>")
if(TARGET nova::client)
  target_link_libraries(test_two_apps PRIVATE nova::client)
  target_compile_definitions(test_two_apps PRIVATE NOVA_HEN_HAVE_SDK_CLIENT=1)
endif()
nova_hen_warnings(test_two_apps)
add_dependencies(test_two_apps nova-bridge-host nova-bridge-host-next)
add_test(NAME two_apps COMMAND test_two_apps)
set_tests_properties(two_apps PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

# nova-watch (tools/) against the host nova-bridge-host, as the hardware test plan uses it.
find_package(Python3 COMPONENTS Interpreter)
if(TARGET nova-watch AND Python3_Interpreter_FOUND)
  add_test(NAME watch_tool COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/test_watch_tool.py
                                   $<TARGET_FILE:nova-bridge-host> $<TARGET_FILE:nova-watch>)
endif()

# tools/release/ with made-up ELFs and answers from GitHub, and the workflows' order, permissions and NOVA-SDK pin. Needs
# bash and jq, no console SDK.
if(Python3_Interpreter_FOUND)
  add_test(NAME release_files COMMAND ${CMAKE_COMMAND} -E env NOVA_BRIDGE_HOST=$<TARGET_FILE:nova-bridge-host>
                                      CMAKE_COMMAND=${CMAKE_COMMAND} NOVA_HEN_ANNOUNCED=${NOVA_HEN_ANNOUNCED}
                                      ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/test_release.py)
endif()
