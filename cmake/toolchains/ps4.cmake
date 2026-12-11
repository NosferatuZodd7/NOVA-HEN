# PS4 build profile: ps4-payload-sdk (https://github.com/ps4-payload-dev/sdk,
# binary release ps4-payload-sdk.zip). Set PS4_PAYLOAD_SDK to the unpacked SDK.
#   cmake -S . -B build-ps4 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ps4.cmake
# Produces nova-hen-ps4.elf (legacy file name), the NOVA Runtime payload for a
# console already in homebrew state, by any activator. Build verified only;
# never run on hardware.
if(NOT PS4_PAYLOAD_SDK)
  set(PS4_PAYLOAD_SDK "$ENV{PS4_PAYLOAD_SDK}")
endif()
if(NOT PS4_PAYLOAD_SDK OR NOT EXISTS "${PS4_PAYLOAD_SDK}/toolchain/orbis.cmake")
  message(FATAL_ERROR "PS4_PAYLOAD_SDK must point to an unpacked ps4-payload-sdk (toolchain/orbis.cmake not found)")
endif()
# try_compile projects re-read this file without the cache; hand the path on.
set(ENV{PS4_PAYLOAD_SDK} "${PS4_PAYLOAD_SDK}")
include("${PS4_PAYLOAD_SDK}/toolchain/orbis.cmake")
set(NOVA_HEN_PLATFORM "ps4" CACHE STRING "" FORCE)
set(NOVA_HEN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CMAKE_VERBOSE_MAKEFILE OFF CACHE BOOL "" FORCE)
# The SDK's orbis-ld wrapper reads PS4_PAYLOAD_SDK from the environment to find
# its linker script; pass the script explicitly so the build does not depend on it.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,-T,${PS4_PAYLOAD_SDK}/ldscripts/elf_x86_64.x")
