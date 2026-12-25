# The PC app's own NOVA code (OrbisLink, src/orbislink/nova) behind a line-driven program, for real_apps.py.
# cmake -S tests/apps -B <build> -DORBISLINK_DIR=<OrbisLink checkout> -DNOVA_SDK_DIR=<nova-sdk checkout>
cmake_minimum_required(VERSION 3.20)
project(nova_real_apps LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(ORBISLINK_WITH_NOVA ON CACHE BOOL "" FORCE)
set(ORBISLINK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ORBISLINK_BUILD_GUI OFF CACHE BOOL "" FORCE)
set(ORBISLINK_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(ORBISLINK_ENABLE_STREAM OFF CACHE BOOL "" FORCE)
add_subdirectory(${ORBISLINK_DIR} orbislink EXCLUDE_FROM_ALL)
add_executable(pc_app pc_app.cpp)
target_link_libraries(pc_app PRIVATE orbislink_nova)
