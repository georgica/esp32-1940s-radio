idf_component_register(
    SRCS 
        "main.c"
        "sd_card.c"
        "wifi.c"
        "http_server.c"
        "audio_player.c"
        "playlist.c"
        "scheduler.c"
        "ota_update.c"
        "radio_dsp.c"
        "knobs.c"
        "tuner.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "web/index.html"
    PRIV_REQUIRES 
        esp_http_server
        fatfs
        esp_wifi
        driver
        esp_adc
        nvs_flash
        minimp3
        app_update
        esp_app_format
        esp_timer
)

