idf_component_register(
    SRCS "main.c"
         "qr_pet_core.c"
         "qr_pet_fountain.c"
         "qr_pet_synth.c"
         "qr_pet_app.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_event esp_hw_support esp_netif esp_timer esp_wifi nvs_flash
)
