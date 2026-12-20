cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)
set(SUPPORTED_TARGETS esp32s31)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(chipcell)

# The heap allocator reserves both RF banks. The linker must also keep
# statically allocated data below bank A, even if the firmware grows.
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE "-Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/radio/banks.ld")
# esp_clk_cpu_freq() otherwise reads a ROM calibration word that is
# unavailable during RF bank ownership. Keep startup on the ROM path.
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE "-Wl,--wrap=esp_rom_get_cpu_ticks_per_us")

if(CONFIG_CHIPCELL_ETHERNET)
    idf_component_get_property(eth_lib esp_eth COMPONENT_LIB)
    target_compile_definitions(${eth_lib} PRIVATE esp_rom_delay_us=chipcell_eth_delay_us)
endif()

if(CONFIG_CHIPCELL_IP)
    idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
    target_compile_definitions(${lwip_lib} PRIVATE ESP_IDF_LWIP_HOOK_FILENAME=\"${CMAKE_CURRENT_SOURCE_DIR}/main/ip_filter.h\")
    target_compile_definitions(${lwip_lib} PRIVATE IP_NAPT_MAX=32 IP_PORTMAP_MAX=1
        IP_NAPT_TIMEOUT_MS_UDP=30000 IP_NAPT_TIMEOUT_MS_ICMP=10000)
endif()
