idf_component_register(SRCS "config_store.c" "journal_frame.c" "records.c" "values.c" "json_store.c" INCLUDE_DIRS "include"
    REQUIRES esp_common json PRIV_REQUIRES nvs_flash esp_partition mbedtls esp_timer esp_hw_support)
