idf_component_register(SRCS "wifi_manager.c" INCLUDE_DIRS "include"
 REQUIRES esp_common json PRIV_REQUIRES storage runtime_status esp_event esp_netif esp_timer esp_wifi lwip log)
