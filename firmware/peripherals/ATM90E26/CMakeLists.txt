idf_component_register(SRCS "ATM90E26.c"
                    INCLUDE_DIRS "include"
                    REQUIRES ATM90E26 esp_driver_spi my_gpio)
