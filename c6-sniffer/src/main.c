#include <string.h>
#include <stdio.h>
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_ieee802154.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define UART_PORT   UART_NUM_1
#define UART_TX_PIN 5     // -> S3 GP1 (RX). Подтвердить по silk C6.
#define UART_RX_PIN 4     // <- S3 GP17 (TX)
#define SNIFF_CHANNEL 15

static void uart_init(void) {
  uart_config_t cfg = {
      .baud_rate = 115200,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      .source_clk = UART_SCLK_DEFAULT,
  };
  uart_driver_install(UART_PORT, 256, 0, 0, NULL, 0);
  uart_param_config(UART_PORT, &cfg);
  uart_set_pin(UART_PORT, UART_TX_PIN, UART_RX_PIN,
               UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

static void uart_line(const char *s) {
  uart_write_bytes(UART_PORT, s, strlen(s));
}

void app_main(void) {
  uart_init();
  esp_ieee802154_enable();
  esp_ieee802154_set_channel(SNIFF_CHANNEL);
  esp_ieee802154_set_promiscuous(true);
  esp_ieee802154_set_rx_when_idle(true);
  esp_ieee802154_receive();
  uart_line("# sniffer started\n");
  uint32_t total = 0;
  while (1) {
    total++;
    uart_line("F,15,TEST,0x0001,0x0000,-50,200\n");
    char s[48];
    snprintf(s, sizeof(s), "S,%lu,1,15\n", (unsigned long)total);
    uart_line(s);
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
