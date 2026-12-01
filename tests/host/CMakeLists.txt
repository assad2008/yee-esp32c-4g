cmake_minimum_required(VERSION 3.16)
project(gateway_host_tests C)
enable_testing()
set(CMAKE_C_STANDARD 11)
set(COMPONENTS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../firmware/components")
add_executable(gateway_core_test core_test.c
    "${COMPONENTS_DIR}/modem/at_stream.c"
    "${COMPONENTS_DIR}/modem/cellular_at.c"
    "${COMPONENTS_DIR}/modem/receive_mode.c"
    "${COMPONENTS_DIR}/sms/send_part.c"
    "${COMPONENTS_DIR}/storage/journal_frame.c"
    "${COMPONENTS_DIR}/cloud_sync/sync_receipt.c")
foreach(component modem sms storage cloud_sync)
    target_include_directories(gateway_core_test PRIVATE "${COMPONENTS_DIR}/${component}/include")
endforeach()
add_test(NAME gateway_core COMMAND gateway_core_test)
add_executable(gateway_pdu_test pdu_test.c "${COMPONENTS_DIR}/sms/pdu.c")
target_include_directories(gateway_pdu_test PRIVATE "${COMPONENTS_DIR}/sms/include")
add_test(NAME gateway_pdu COMMAND gateway_pdu_test)
