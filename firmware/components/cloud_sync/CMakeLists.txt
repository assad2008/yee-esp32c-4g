idf_component_register(SRCS "sync_receipt.c" "cloud_client.c" INCLUDE_DIRS "include"
 REQUIRES json PRIV_REQUIRES esp-tls mailbox storage runtime_status esp_http_client mbedtls)
