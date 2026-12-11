# PS4 payload (ps4-payload-sdk). Only this directory may use PS4 SDK headers.
add_executable(nova-hen-ps4 main.cpp ps4_platform.cpp)
target_link_libraries(nova-hen-ps4 PRIVATE nova_hen_core)
set_target_properties(nova-hen-ps4 PROPERTIES OUTPUT_NAME nova-hen-ps4.elf)
nova_hen_warnings(nova-hen-ps4)
