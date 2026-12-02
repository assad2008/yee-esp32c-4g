idf_component_register(SRCS "library.c" INCLUDE_DIRS "include"
    REQUIRES json storage sms
    PRIV_REQUIRES freertos log)
