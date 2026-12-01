idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    REQUIRES my_wifi my_gpio my_i2c meter_http_server ATM90E26 pfc_task spiffs_storage)
