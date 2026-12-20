idf_component_register(
    SRCS "main.c" "ethernet.c" "cal.c" "cal_radio.c" "fft128.c" "radio.c" "replay.c"
         "../radio/rf_profile.c" "../radio/rf_copy.c" "../radio/rf_copy.S"
    INCLUDE_DIRS "." "../radio" "waveform"
    REQUIRES esp_psram lwip esp_eth esp_netif esp_event esp_system esp_wifi esp_phy nvs_flash esp_timer esp_hw_support heap mbedtls bootloader_support)
if(CONFIG_CHIPCELL_PRACH)
    target_sources(${COMPONENT_LIB} PRIVATE "prach.c")
endif()
if(CONFIG_CHIPCELL_RAR)
    target_sources(${COMPONENT_LIB} PRIVATE "rar_tx.c" "msg3.c" "sr.c" "connection.c" "eps.c" "eps_crypto.c" "subscriber.c")
endif()
target_compile_options(${COMPONENT_LIB} PRIVATE -O3)
if(CONFIG_CHIPCELL_IP)
    target_sources(${COMPONENT_LIB} PRIVATE "bearer.c" "gateway.c")
    if(NOT CONFIG_CHIPCELL_ETHERNET)
        target_sources(${COMPONENT_LIB} PRIVATE "page.c")
    endif()
endif()
