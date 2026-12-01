idf_component_register(SRCS "at_stream.c" "receive_mode.c" "modem_probe.c" "cellular_at.c" INCLUDE_DIRS "include"
 REQUIRES board esp_common json PRIV_REQUIRES mailbox runtime_status esp_driver_gpio esp_driver_uart freertos log)
