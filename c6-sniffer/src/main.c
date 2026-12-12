#include <string.h>
#include <stdio.h>
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_ieee802154.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#define UART_PORT   UART_NUM_1
// C6-side UART pins (unchanged). The S3 side moved from GP1/GP17 to
// GP44/GP43 (the board's UART0 pads on the P1 header) to stop clashing with
// the scroll wheel, which sits on I2C1 with SDA=GPIO1 on the S3.
//
//   S3 GP43 (TX) ---> C6 GPIO4  (RX)
//   S3 GP44 (RX) <--- C6 GPIO5  (TX)
//   GND           ---  GND
#define UART_TX_PIN 5     // -> S3 GP44 (RX)
#define UART_RX_PIN 4     // <- S3 GP43 (TX)
#define SNIFF_CHANNEL 20   // user's Zigbee network channel (found by scan). Task 11 adds BOOT hop.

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

// ---------------------------------------------------------------------------
// Real promiscuous RX.
//
// esp_ieee802154_receive_done() runs in ISR context on the C6 (dispatched
// straight from the radio interrupt, see esp_ieee802154_dev.c:isr_handle_rx_done,
// which is IRAM_ATTR). uart_write_bytes()/snprintf() are NOT ISR-safe (the UART
// driver takes a FreeRTOS mutex), so the callback only does IRAM-safe field
// extraction and hands a small struct to app_main via a queue; all string
// formatting and UART writes happen in task context.
//
// ESP-IDF 6.0.1 also requires esp_ieee802154_receive_handle_done(frame) to be
// called after a received frame is consumed, to release its slot back to the
// (small, fixed-size) driver RX buffer pool -- see
// esp_ieee802154_dev.c:ieee802154_receive_handle_done(). The task brief's
// reference snippet did not call this; without it the pool fills up after a
// handful of frames and the radio silently stops delivering new ones. It is
// called here immediately after parsing, before re-arming RX.
// ---------------------------------------------------------------------------

typedef enum {
  FRAME_BEACON = 0,
  FRAME_DATA = 1,
  FRAME_ACK = 2,
  FRAME_CMD = 3,
  FRAME_MAC = 4,
} frame_type_t;

typedef struct {
  uint8_t channel;
  frame_type_t type;
  bool src_valid;
  uint16_t src;
  bool dst_valid;
  uint16_t dst;
  int8_t rssi;
  uint8_t lqi;
} frame_msg_t;

static volatile uint32_t g_total = 0;
static QueueHandle_t s_frame_queue = NULL;

static const char *frame_type_str(frame_type_t t) {
  switch (t) {
    case FRAME_BEACON: return "BEACON";
    case FRAME_DATA:   return "DATA";
    case FRAME_ACK:    return "ACK";
    case FRAME_CMD:    return "CMD";
    default:           return "MAC";
  }
}

// Колбэк IDF (ISR context, IRAM): data[0] = длина PSDU, далее сам PSDU.
// RX-only: re-arms receive, never transmits.
void IRAM_ATTR esp_ieee802154_receive_done(uint8_t *data,
                                            esp_ieee802154_frame_info_t *info) {
  g_total++;

  int len = data[0];
  uint8_t *p = data + 1;
  uint16_t fcf = (len >= 2) ? (p[0] | (p[1] << 8)) : 0;

  frame_msg_t msg;
  msg.channel = info->channel;
  msg.rssi = info->rssi;
  msg.lqi = info->lqi;
  msg.type = (frame_type_t)(fcf & 0x7);
  msg.src_valid = false;
  msg.dst_valid = false;
  msg.src = 0;
  msg.dst = 0;

  // Извлечение short-адресов: только для типичного случая short/short.
  // Иначе оставляем невалидными -> печатается '?'. Полный разбор
  // адресации (extended, PAN not compressed, etc.) -- работа Wireshark.
  uint8_t dmode = (fcf >> 10) & 0x3;  // dest addr mode
  uint8_t smode = (fcf >> 14) & 0x3;  // src addr mode
  int off = 3;                        // FCF(2) + seq(1)
  if (dmode == 2 && len >= off + 4) {  // dst PAN(2)+short(2)
    msg.dst = p[off + 2] | (p[off + 3] << 8);
    msg.dst_valid = true;
    off += 4;
    if (smode == 2 && len >= off + 2) {  // src short (PAN compressed)
      msg.src = p[off] | (p[off + 1] << 8);
      msg.src_valid = true;
    }
  }

  // Release the RX buffer slot back to the driver, then immediately
  // re-arm receive. RX-only: no esp_ieee802154_transmit() anywhere.
  esp_ieee802154_receive_handle_done(data);
  esp_ieee802154_receive();

  if (s_frame_queue) {
    BaseType_t hp_task_woken = pdFALSE;
    xQueueSendFromISR(s_frame_queue, &msg, &hp_task_woken);
    if (hp_task_woken) {
      portYIELD_FROM_ISR();
    }
  }
}

static void emit_frame_line(const frame_msg_t *m) {
  char src[8], dst[8];
  if (m->src_valid) {
    snprintf(src, sizeof(src), "0x%04x", m->src);
  } else {
    snprintf(src, sizeof(src), "?");
  }
  if (m->dst_valid) {
    snprintf(dst, sizeof(dst), "0x%04x", m->dst);
  } else {
    snprintf(dst, sizeof(dst), "?");
  }

  char line[64];
  snprintf(line, sizeof(line), "F,%d,%s,%s,%s,%d,%u\n",
           m->channel, frame_type_str(m->type), src, dst, m->rssi, m->lqi);
  uart_line(line);
}

void app_main(void) {
  uart_init();

  s_frame_queue = xQueueCreate(16, sizeof(frame_msg_t));

  esp_ieee802154_enable();
  esp_ieee802154_set_channel(SNIFF_CHANNEL);
  esp_ieee802154_set_promiscuous(true);
  esp_ieee802154_set_rx_when_idle(true);
  esp_ieee802154_receive();
  uart_line("# sniffer started\n");

  TickType_t last_summary = xTaskGetTickCount();
  while (1) {
    frame_msg_t msg;
    if (xQueueReceive(s_frame_queue, &msg, pdMS_TO_TICKS(50)) == pdTRUE) {
      emit_frame_line(&msg);
    }

    TickType_t now = xTaskGetTickCount();
    if ((now - last_summary) >= pdMS_TO_TICKS(1000)) {
      last_summary = now;
      char s[48];
      // unique_devices C6 не считает (это делает S3 по таблице) -> 0.
      snprintf(s, sizeof(s), "S,%lu,0,%d\n",
               (unsigned long)g_total, esp_ieee802154_get_channel());
      uart_line(s);
    }
  }
}
