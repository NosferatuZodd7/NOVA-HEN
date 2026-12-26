cmake_minimum_required(VERSION 3.16)
project(nova-hen VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(NOVA_HEN_PLATFORM "host" CACHE STRING "Platform backend: host | ps4 | ps5")
set_property(CACHE NOVA_HEN_PLATFORM PROPERTY STRINGS host ps4 ps5)
set(NOVA_SDK_DIR "${CMAKE_SOURCE_DIR}/../nova-sdk" CACHE PATH "nova-sdk checkout (provides nova::protocol)")
# NOVA-SDK commit this tree is tested against; keep NOVA_SDK_REF in .github/workflows/ci.yml and release.yml
# equal (the release_files test compares them).
set(NOVA_SDK_COMMIT "07c9f5210fdc896f4ac1a27aef524a5f249d5800")  # fetched when NOVA_SDK_DIR is absent
option(NOVA_HEN_BUILD_TESTS "Build NOVA-HEN tests (host only)" ON)
option(NOVA_HEN_SDK_CLIENT "Also build nova::client from nova-sdk for the integration test" ON)
option(NOVA_HEN_WERROR "Treat warnings as errors" OFF)
set(NOVA_HEN_RELEASE "" CACHE STRING "Release this build is, e.g. 0.1.0-dev.3; set by release.yml only")
include(cmake/release.cmake)

find_package(Threads REQUIRED)

# ---- nova-sdk: envelopes, codec, crypto, WebSocket framing (never duplicated here)
set(NOVA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NOVA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(NOVA_BUILD_MOCK_BRIDGE OFF CACHE BOOL "" FORCE)
set(NOVA_BUILD_C_API OFF CACHE BOOL "" FORCE)
set(NOVA_INSTALL OFF CACHE BOOL "" FORCE)
set(_nova_client OFF)
if(WIN32 OR (NOVA_HEN_PLATFORM STREQUAL "host" AND NOVA_HEN_BUILD_TESTS AND NOVA_HEN_SDK_CLIENT))
  set(_nova_client ON)
endif()
if(EXISTS "${NOVA_SDK_DIR}/protocol/CMakeLists.txt")
  if(_nova_client AND NOT EXISTS "${NOVA_SDK_DIR}/client/CMakeLists.txt")
    set(_nova_client OFF)
  endif()
  set(NOVA_BUILD_CLIENT ${_nova_client} CACHE BOOL "" FORCE)
  add_subdirectory("${NOVA_SDK_DIR}" "${CMAKE_BINARY_DIR}/nova-sdk")
  set(_nova_sdk_src "${NOVA_SDK_DIR}")
  message(STATUS "nova-sdk: using ${NOVA_SDK_DIR}")
  execute_process(COMMAND git -C "${NOVA_SDK_DIR}" describe --always --dirty --abbrev=40 --exclude=* OUTPUT_VARIABLE _sdk_head
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(_sdk_head AND NOT _sdk_head STREQUAL NOVA_SDK_COMMIT)
    message(WARNING "nova-sdk checkout is at ${_sdk_head}; NOVA-HEN is tested with ${NOVA_SDK_COMMIT}")
  endif()
else()
  set(NOVA_BUILD_CLIENT ${_nova_client} CACHE BOOL "" FORCE)
  include(FetchContent)
  FetchContent_Declare(nova_sdk
    GIT_REPOSITORY https://github.com/NosferatuZodd7/nova-sdk.git
    GIT_TAG ${NOVA_SDK_COMMIT})
  FetchContent_MakeAvailable(nova_sdk)
  set(_nova_sdk_src "${nova_sdk_SOURCE_DIR}")
  message(STATUS "nova-sdk: fetched from GitHub")
endif()

function(nova_hen_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
    if(NOVA_HEN_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()
    return()
  endif()
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Wnon-virtual-dtor)
  if(NOVA_HEN_WERROR)
    target_compile_options(${target} PRIVATE -Werror)
  endif()
endfunction()

# ---- Windows: only the nova-watch tool (hardware test plan); the runtime and its tests are POSIX only.
if(WIN32)
  file(STRINGS "${_nova_sdk_src}/client/src/socket_util.cpp" _nova_winsock REGEX "WSAStartup")
  if(NOT _nova_winsock)
    message(FATAL_ERROR "nova-watch on Windows needs a NOVA-SDK with the Winsock transport (173b889 or later)")
  endif()
  add_executable(nova-watch tools/nova-watch/nova_watch.cpp)
  target_link_libraries(nova-watch PRIVATE nova::client crypt32)  # crypt32: DPAPI for the stored credential
  nova_hen_warnings(nova-watch)
  return()
endif()

# ---- shared core: no Orbis/Prospero headers may be included by these sources
add_library(nova_hen_core STATIC
  source/common/core/clock.cpp
  source/common/core/fs.cpp
  source/common/logging/logging.cpp
  source/common/config/config.cpp
  source/common/events/event_bus.cpp
  source/common/jobs/jobs.cpp
  source/common/profiles/profiles.cpp
  source/common/diagnostics/diagnostics.cpp
  source/common/compatibility/compatibility.cpp
  source/services/plugin_manager/plugin_manager.cpp
  source/services/telemetry/telemetry.cpp
  source/services/game_context/game_context.cpp
  source/services/storage/storage.cpp
  source/services/files/files.cpp
  source/services/klog/klog_relay.cpp
  source/services/disk_space/disk_space.cpp
  source/services/updates/updates.cpp
  source/services/recovery/recovery.cpp
  source/bridge/server/rate_limiter.cpp
  source/bridge/server/bridge.cpp
  source/bridge/auth/auth.cpp
  source/bridge/remote_play/remote_play.cpp
  source/bridge/capabilities/capabilities.cpp
  source/bridge/events/event_broker.cpp
  source/bridge/rpc/rpc.cpp
  source/bridge/rpc/handlers.cpp
  source/bridge/transport/server.cpp
  source/main/runtime.cpp)
target_include_directories(nova_hen_core PUBLIC include)
target_link_libraries(nova_hen_core PUBLIC nova::protocol Threads::Threads)
target_compile_definitions(nova_hen_core PUBLIC NOVA_HEN_VERSION="${PROJECT_VERSION}")
set_property(SOURCE source/bridge/server/bridge.cpp APPEND PROPERTY COMPILE_DEFINITIONS
             NOVA_HEN_ANNOUNCED="${NOVA_HEN_ANNOUNCED}")
nova_hen_warnings(nova_hen_core)

if(NOVA_HEN_PLATFORM STREQUAL "host")
  # Test hooks such as nova-bridge-host --session-ttl-ms; never defined for the console ELFs.
  target_compile_definitions(nova_hen_core PUBLIC NOVA_HEN_HOST_ONLY=1)
  add_library(nova_hen_platform_host STATIC source/platform/host/host_platform.cpp)
  target_link_libraries(nova_hen_platform_host PUBLIC nova_hen_core)
  nova_hen_warnings(nova_hen_platform_host)

  add_executable(nova-bridge-host source/main/nova_bridge_host.cpp)
  target_link_libraries(nova-bridge-host PRIVATE nova_hen_platform_host)
  nova_hen_warnings(nova-bridge-host)

  # Event watcher for docs/HARDWARE_TEST_PLAN.md; needs NOVA-SDK's client.
  if(TARGET nova::client)
    add_executable(nova-watch tools/nova-watch/nova_watch.cpp)
    target_link_libraries(nova-watch PRIVATE nova_hen_core nova::client)
    nova_hen_warnings(nova-watch)
  endif()

  if(NOVA_HEN_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
  endif()
elseif(NOVA_HEN_PLATFORM STREQUAL "ps4" OR NOVA_HEN_PLATFORM STREQUAL "ps5")
  add_subdirectory(source/platform/${NOVA_HEN_PLATFORM})
else()
  message(FATAL_ERROR "NOVA_HEN_PLATFORM must be host, ps4 or ps5")
endif()
