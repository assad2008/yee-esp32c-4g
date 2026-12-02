idf_component_register(SRCS "scheduler.c" INCLUDE_DIRS "include"
    REQUIRES json mailbox storage sms
    PRIV_REQUIRES freertos log)
