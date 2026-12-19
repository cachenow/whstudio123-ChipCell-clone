cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(SUPPORTED_TARGETS esp32s31)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(chipcell)

# The heap allocator reserves both RF banks. The linker must also keep
# statically allocated data below bank A, even if the firmware grows.
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/radio/banks.ld")

if(CONFIG_CHIPCELL_ETHERNET)
    idf_component_get_property(eth_lib esp_eth COMPONENT_LIB)
    target_compile_definitions(${eth_lib} PRIVATE esp_rom_delay_us=chipcell_eth_delay_us)
endif()
