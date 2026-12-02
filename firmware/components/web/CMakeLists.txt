idf_component_register(SRCS "gateway_web.c" "auth.c" "basic.c" INCLUDE_DIRS "include"
 REQUIRES esp_https_server esp_http_server PRIV_REQUIRES modem mailbox network cloud_sync scheduler library runtime_status mbedtls esp-tls esp_timer nvs_flash esp_system lwip app_update bootloader_support esp_partition spi_flash esp_driver_tsens)
set(desktop_ui "${CMAKE_CURRENT_LIST_DIR}/../../../webui/src")
target_add_binary_data(${COMPONENT_LIB} "${desktop_ui}/app.css" TEXT RENAME_TO gw_desktop_css)
target_add_binary_data(${COMPONENT_LIB} "${desktop_ui}/app.js" TEXT RENAME_TO gw_desktop_js)
