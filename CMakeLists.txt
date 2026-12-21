cmake_minimum_required(VERSION 3.22)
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

if(CONFIG_CHIPCELL_IP)
    # The S31 ROM stack guard lives in radio bank B. A TCP SYN may
    # straddle a bank switch. Use upstream lwIP's identical ISN hook
    # with its software backend, keeping IDF's per-boot initialization.
    if(NOT CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT OR CONFIG_LWIP_PPP_SUPPORT)
        message(FATAL_ERROR "ChipCell requires the default TCP ISN hook and PPP disabled")
    endif()
    idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
    idf_component_get_property(lwip_dir lwip COMPONENT_DIR)
    get_target_property(lwip_sources ${lwip_lib} SOURCES)
    set(isn_src ${lwip_sources})
    list(FILTER isn_src INCLUDE REGEX "/tcp_isn_default[.]c$")
    list(LENGTH isn_src isn_count)
    if(NOT isn_count EQUAL 1)
        message(FATAL_ERROR "Review the TCP ISN hook for this ESP-IDF revision")
    endif()
    list(REMOVE_ITEM lwip_sources "${isn_src}")
    set_property(TARGET ${lwip_lib} PROPERTY SOURCES "${lwip_sources}")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/main/lwip_isn.c" TARGET_DIRECTORY ${lwip_lib}
        PROPERTIES INCLUDE_DIRECTORIES "${lwip_dir}/lwip/src;${lwip_dir}/lwip/contrib/addons")
    target_sources(${lwip_lib} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/main/lwip_isn.c")
endif()

if(CONFIG_CHIPCELL_ETHERNET)
    idf_component_get_property(eth_lib esp_eth COMPONENT_LIB)
    target_compile_definitions(${eth_lib} PRIVATE esp_rom_delay_us=chipcell_eth_delay_us)
endif()

if(CONFIG_CHIPCELL_IP AND CONFIG_CHIPCELL_ETHERNET)
    idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
    target_compile_definitions(${lwip_lib} PRIVATE ESP_IDF_LWIP_HOOK_FILENAME=\"${CMAKE_CURRENT_SOURCE_DIR}/main/ip_filter.h\")
    target_compile_definitions(${lwip_lib} PRIVATE IP_NAPT_MAX=64 IP_PORTMAP_MAX=1
        IP_NAPT_TIMEOUT_MS_UDP=10000 IP_NAPT_TIMEOUT_MS_ICMP=10000)
    # The pinned lwIP frees and reinserts a live entry to update LRU.
    # Freeing also sends RST to both peers on a retransmitted SYN.
    # GC already scans all timestamps. Leave live entries linked.
    get_target_property(lwip_sources ${lwip_lib} SOURCES)
    set(napt_src ${lwip_sources})
    list(FILTER napt_src INCLUDE REGEX "/ip4_napt[.]c$")
    list(LENGTH napt_src napt_count)
    if(NOT napt_count EQUAL 1)
        message(FATAL_ERROR "Expected one IPv4 NAPT source in the pinned lwIP")
    endif()
    idf_component_get_property(lwip_dir lwip COMPONENT_DIR)
    get_filename_component(napt_path "${napt_src}" ABSOLUTE BASE_DIR "${lwip_dir}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${napt_path}")
    file(READ "${napt_path}" napt)
    string(REPLACE "    /* move this entry to the top of napt_list */\n    ip_napt_free(t);\n    ip_napt_insert(t);"
        "    /* Retain the mapping and its refreshed timestamp. */" fixed "${napt}")
    if(fixed STREQUAL napt)
        message(FATAL_ERROR "Review the NAPT refresh path for this ESP-IDF revision")
    endif()
    set(local_napt "${CMAKE_CURRENT_BINARY_DIR}/chipcell_napt.c")
    file(CONFIGURE OUTPUT "${local_napt}" CONTENT "${fixed}" @ONLY)
    list(REMOVE_ITEM lwip_sources "${napt_src}")
    set_property(TARGET ${lwip_lib} PROPERTY SOURCES "${lwip_sources};${local_napt}")
    set_source_files_properties("${local_napt}" TARGET_DIRECTORY ${lwip_lib}
        PROPERTIES COMPILE_FLAGS "-Wno-unused-but-set-variable")
endif()
