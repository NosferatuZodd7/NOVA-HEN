# PS5 payload (ps5-payload-sdk). Only this directory may use PS5 SDK headers.
add_executable(nova-hen-ps5 main.cpp ps5_platform.cpp)
target_link_libraries(nova-hen-ps5 PRIVATE nova_hen_core)
set_target_properties(nova-hen-ps5 PROPERTIES OUTPUT_NAME nova-hen-ps5.elf)
nova_hen_warnings(nova-hen-ps5)
