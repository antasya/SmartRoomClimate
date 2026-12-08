idf_component_register(SRCS "app_main.c" "climate_logic.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_rainmaker rmaker_app_network rmaker_app_insights
                                     nvs_flash esp_wifi esp_timer esp_lcd
                                     esp_driver_gpio esp_driver_i2c)