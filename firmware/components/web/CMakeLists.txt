idf_component_register(SRCS "gateway_web.c" "auth.c" "basic.c" INCLUDE_DIRS "include"
 REQUIRES esp_https_server esp_http_server PRIV_REQUIRES modem mailbox network cloud_sync runtime_status mbedtls nvs_flash esp_system lwip)
