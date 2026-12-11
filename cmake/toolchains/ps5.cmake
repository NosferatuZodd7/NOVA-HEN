# PS5 build profile: ps5-payload-sdk (https://github.com/ps5-payload-dev/sdk,
# binary release ps5-payload-sdk.zip). Set PS5_PAYLOAD_SDK to the unpacked SDK.
#   cmake -S . -B build-ps5 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ps5.cmake
# Produces nova-hen-ps5.elf (legacy file name), the NOVA Runtime payload for a
# console already in homebrew state, by any activator. Build verified only;
# never run on hardware.
if(NOT PS5_PAYLOAD_SDK)
  set(PS5_PAYLOAD_SDK "$ENV{PS5_PAYLOAD_SDK}")
endif()
if(NOT PS5_PAYLOAD_SDK OR NOT EXISTS "${PS5_PAYLOAD_SDK}/toolchain/prospero.cmake")
  message(FATAL_ERROR "PS5_PAYLOAD_SDK must point to an unpacked ps5-payload-sdk (toolchain/prospero.cmake not found)")
endif()
# try_compile projects re-read this file without the cache; hand the path on.
set(ENV{PS5_PAYLOAD_SDK} "${PS5_PAYLOAD_SDK}")
include("${PS5_PAYLOAD_SDK}/toolchain/prospero.cmake")
set(NOVA_HEN_PLATFORM "ps5" CACHE STRING "" FORCE)
set(NOVA_HEN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CMAKE_VERBOSE_MAKEFILE OFF CACHE BOOL "" FORCE)
