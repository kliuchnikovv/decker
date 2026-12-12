# `src` is PlatformIO's main component -> implicitly requires all components
# (eppp_link managed dep, esp_wifi, esp_netif, nvs_flash, ...). No REQUIRES
# line needed (Phase-1 Task 2 finding).
idf_component_register(SRCS "main.c" "c6_mode.c" "c6_wifi.c" "c6_control.c" "c6_vpn.c" "c6_led.c" "c6_sniffer.c" INCLUDE_DIRS ".")
