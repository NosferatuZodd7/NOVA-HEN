set(NOVA_HEN_TESTS common jobs profiles services bridge security transport files_klog disk_space)
foreach(t ${NOVA_HEN_TESTS})
  add_executable(test_${t} test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE nova_hen_platform_host)
  target_compile_definitions(test_${t} PRIVATE NOVA_HEN_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
  nova_hen_warnings(test_${t})
  add_test(NAME ${t} COMMAND test_${t})
endforeach()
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
