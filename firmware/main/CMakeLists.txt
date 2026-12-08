if(VOICE_MOUSE_REMOTE)
    set(app_source "mouse_test.c" "remote_input.c" "ble_voice.c")
elseif(VOICE_MOUSE_HID_TEST)
    set(app_source "mouse_test.c")
else()
    set(app_source "main.c")
endif()

idf_component_register(SRCS ${app_source}
                       PRIV_REQUIRES gen_bmgr_codes bt esp_hid esp_driver_gpio
                                     esp_driver_i2c esp_driver_touch_sens esp_timer nvs_flash log)
if(VOICE_MOUSE_REMOTE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE VOICE_MOUSE_REMOTE=1)
endif()
