idf_component_register(SRCS "main.c" "rid_extract.c"
                       INCLUDE_DIRS "."
                       REQUIRES bt esp_wifi nvs_flash esp_timer)
