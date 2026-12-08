# `src` is PlatformIO's main component -> implicitly requires all components
# (eppp_link managed dep, esp_wifi, esp_netif, ...). No REQUIRES line needed.
idf_component_register(SRCS "main.c" INCLUDE_DIRS ".")
