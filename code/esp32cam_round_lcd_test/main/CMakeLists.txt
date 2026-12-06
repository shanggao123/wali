idf_component_register(SRCS "main.cc"
                            "eye/eye_manager.cc"
                            "eye/eye_player.cc"
                            "mainboard/mainboard_comm.cc"
                            "storage/resource_store.cc"
                            "platform/local_web.cc"
                            "platform/wifi_network.cc"
                            "ota/ota_manager.cc"
                       PRIV_REQUIRES esp_lcd esp_driver_spi esp_driver_gpio esp_driver_uart esp_lcd_gc9a01
                           esp_partition app_update nvs_flash esp_wifi esp_event esp_netif esp_http_server esp_http_client esp_timer mbedtls lwip espressif__cjson espressif__mdns
                       INCLUDE_DIRS "."
                       EMBED_FILES
                           "assets/sharingan_fields.bin"
                           "assets/sharingan_background.bin"
                           "assets/pair_07_left.rgb565"
                           "assets/pair_07_right.rgb565"
                           "assets/pair_08_left.rgb565"
                           "assets/pair_08_right.rgb565"
                           "assets/pair_09_left.rgb565"
                           "assets/pair_09_right.rgb565"
                           "assets/pair_10_left.rgb565"
                           "assets/pair_10_right.rgb565")
