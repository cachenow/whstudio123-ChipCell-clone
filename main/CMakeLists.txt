idf_component_register(
    SRCS "main.c" "cal.c" "cal_radio.c" "fft128.c" "radio.c" "replay.c"
         "../radio/rf_profile.c" "../radio/rf_copy.c" "../radio/rf_copy.S"
    INCLUDE_DIRS "." "../radio" "waveform"
    REQUIRES esp_system esp_wifi esp_phy nvs_flash esp_timer esp_hw_support heap)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3)
