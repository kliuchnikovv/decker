// C6 sniffer role — 802.15.4 promiscuous RX, streamed to the deck over UART.
// See c6_sniffer.h for the wiring and the rationale (shared wires with the
// gateway's eppp SPI link; roles are mutually exclusive because the C6 has one
// 2.4 GHz radio).
//
// Ported from the standalone c6-sniffer/ project. Channel 20 is the user's
// Zigbee network (hardware-verified by channel scan); the BOOT-button channel
// hop lands on top of this (sniffer plan Task 11).
#include <string.h>
#include <stdio.h>

#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_ieee802154.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"

#include "c6_sniffer.h"
#include "c6_mode.h"

static const char *TAG = "c6-sniff";

// UART to the deck. These pads are the SAME wires the gateway's eppp SPI
// link uses, and the solder fixes the DIRECTION of each wire, not its
// function:
//
//   wire S3_43 <-> C6_19 : in SPI this carried S3->C6 (MOSI, S3 = master)
//   wire S3_44 <-> C6_20 : in SPI this carried C6->S3 (MISO, C6 = slave)
//
// So for UART the same two wires mean:
//   S3_43 = TX -> C6_19 = RX
//   C6_20 = TX -> S3_44 = RX
//
// i.e. on the C6: TX = GPIO20, RX = GPIO19. Getting this backwards still
// "works" in the sense that bytes arrive, but every one of them is garbage:
// both ends drive the same wire in the same direction.
#define SNIFF_UART_PORT   UART_NUM_1
#define SNIFF_UART_TX_PIN 20   // -> S3 GPIO44 (RX)   [wire was SPI MISO: C6->S3]
#define SNIFF_UART_RX_PIN 19   // <- S3 GPIO43 (TX)   [wire was SPI MOSI: S3->C6]
#define SNIFF_BAUD        115200

// The user's Zigbee network. A channel scan on the real hardware found it
// here; ch15 was empty.
#define SNIFF_CHANNEL 20

// BOOT button on the C6 devkit (GPIO9, active-low). Pressing it hops to the
// next 802.15.4 channel and reports the new channel to the deck with a "#"
// line, which the deck's Status screen shows.
//
// GPIO9 is a strapping pin, but it is only meaningful at reset; as a runtime
// input it reads the button normally.
#define BOOT_BTN_GPIO  9
#define CH_MIN         11
#define CH_MAX         26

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
  bool pan_valid;
  uint16_t pan;
  bool ext_valid;
  uint8_t ext[8];       // big-endian IEEE 64-bit src address
  uint8_t len;
  uint8_t seq;
  uint8_t cmd_id;       // 802.15.4 MAC command ID when type == FRAME_CMD && !sec
  bool sec;
  bool nwk_src_valid;
  uint16_t nwk_src;
  bool cap_valid;
  uint8_t cap;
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

static void uart_init(void) {
  uart_config_t cfg = {
      .baud_rate = SNIFF_BAUD,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      .source_clk = UART_SCLK_DEFAULT,
  };
  uart_driver_install(SNIFF_UART_PORT, 256, 0, 0, NULL, 0);
  uart_param_config(SNIFF_UART_PORT, &cfg);
  uart_set_pin(SNIFF_UART_PORT, SNIFF_UART_TX_PIN, SNIFF_UART_RX_PIN,
               UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

static void uart_line(const char *s) {
  uart_write_bytes(SNIFF_UART_PORT, s, strlen(s));
}

// BOOT button input: active-low with the on-board pull-up.
static void boot_btn_init(void) {
  gpio_config_t io = {
      .pin_bit_mask = 1ULL << BOOT_BTN_GPIO,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
  };
  gpio_config(&io);
}

// Switch the radio to another channel and RE-ARM reception.
//
// esp_ieee802154_set_channel() only moves the radio; it does not re-arm the
// receiver. On the C6 the pending RX is bound to the old channel, so after a
// change the promiscuous RX silently stops delivering frames -- the summary
// line keeps reporting the new channel, but no F,... lines arrive anymore.
// Re-arming with esp_ieee802154_receive() restores reception.
//
// Verified on hardware: without the re-arm, hopping ch20 -> ch21 -> ch20
// left the radio deaf (frames stayed at 4); with it, frames resume at once.
static void switch_channel(int ch) {
  esp_ieee802154_set_channel(ch);
  esp_ieee802154_receive();     // re-arm: the pending RX was on the old channel
  char h[32];
  snprintf(h, sizeof(h), "# channel hop -> %d\n", ch);
  uart_line(h);
  ESP_LOGI(TAG, "channel -> %d (re-armed)", ch);
}

// Advance to the next 802.15.4 channel (11..26, wrapping) and tell the deck.
static void hop_channel(void) {
  int ch = esp_ieee802154_get_channel() + 1;
  if (ch > CH_MAX) ch = CH_MIN;
  switch_channel(ch);
}

// Jump straight to a given channel (console command; the BOOT button hops
// one step at a time).
static void set_channel(int ch) {
  if (ch < CH_MIN || ch > CH_MAX) {
    ESP_LOGW(TAG, "channel %d out of range (%d..%d)", ch, CH_MIN, CH_MAX);
    return;
  }
  switch_channel(ch);
}

// "ch" -> print the current channel; "ch <n>" -> jump to channel n;
// "ch +" / "ch -" -> step one channel.
int c6_sniffer_channel_cmd(int argc, char **argv) {
  int cur = esp_ieee802154_get_channel();
  if (argc == 1) {
    printf("channel %d\n", cur);
    return 0;
  }
  const char *a = argv[1];
  if (strcmp(a, "+") == 0) { hop_channel(); return 0; }
  if (strcmp(a, "-") == 0) {
    int ch = cur - 1; if (ch < CH_MIN) ch = CH_MAX;
    set_channel(ch);
    return 0;
  }
  int ch = atoi(a);
  if (ch == 0) { printf("usage: ch | ch <11..26> | ch + | ch -\n"); return 1; }
  set_channel(ch);
  return 0;
}

// ---------------------------------------------------------------------------
// Real promiscuous RX.
//
// esp_ieee802154_receive_done() runs in ISR context on the C6 (dispatched
// straight from the radio interrupt, see esp_ieee802154_dev.c:isr_handle_rx_done,
// which is IRAM_ATTR). uart_write_bytes()/snprintf() are NOT ISR-safe (the UART
// driver takes a FreeRTOS mutex), so the callback only does IRAM-safe field
// extraction and hands a small struct to the task via a queue; all string
// formatting and UART writes happen in task context.
//
// ESP-IDF also requires esp_ieee802154_receive_handle_done(frame) to be called
// after a received frame is consumed, to release its slot back to the (small,
// fixed-size) driver RX buffer pool -- see
// esp_ieee802154_dev.c:ieee802154_receive_handle_done(). Without it the pool
// fills up after a handful of frames and the radio silently stops delivering
// new ones. It is called here immediately after parsing, before re-arming RX.
// ---------------------------------------------------------------------------

// RX-only: re-arms receive, never transmits.
void IRAM_ATTR esp_ieee802154_receive_done(uint8_t *data,
                                            esp_ieee802154_frame_info_t *info) {
  g_total++;

  int len = data[0];
  uint8_t *p = data + 1;
  uint16_t fcf = (len >= 2) ? (p[0] | (p[1] << 8)) : 0;

  frame_msg_t msg;
  memset(&msg, 0, sizeof(msg));
  msg.channel = info->channel;
  msg.rssi = info->rssi;
  msg.lqi = info->lqi;
  msg.type = (frame_type_t)(fcf & 0x7);
  msg.len = (len > 255) ? 255 : (uint8_t)len;
  msg.seq = (len >= 3) ? p[2] : 0;
  msg.sec = ((fcf >> 3) & 0x1) != 0;

  // Full 802.15.4 MAC addressing extraction (short/ext + PAN ID + MAC cmd).
  bool pan_comp = ((fcf >> 6) & 0x1) != 0;
  uint8_t dmode = (fcf >> 10) & 0x3;  // dest addr mode
  uint8_t smode = (fcf >> 14) & 0x3;  // src addr mode
  int off = 3;                        // FCF(2) + seq(1)
  if (dmode == 2 && len >= off + 4) {
    msg.pan = p[off] | (p[off + 1] << 8);
    msg.pan_valid = true;
    msg.dst = p[off + 2] | (p[off + 3] << 8);
    msg.dst_valid = true;
    off += 4;
  } else if (dmode == 3 && len >= off + 10) {
    msg.pan = p[off] | (p[off + 1] << 8);
    msg.pan_valid = true;
    off += 10;
  }

  if (smode != 0) {
    if (!(pan_comp && dmode != 0)) {
      if (len >= off + 2) {
        if (!msg.pan_valid) {
          msg.pan = p[off] | (p[off + 1] << 8);
          msg.pan_valid = true;
        }
        off += 2;
      } else {
        smode = 0;
      }
    }
    if (smode == 2 && len >= off + 2) {
      msg.src = p[off] | (p[off + 1] << 8);
      msg.src_valid = true;
      off += 2;
    } else if (smode == 3 && len >= off + 8) {
      // 802.15.4 transmits 64-bit extended address LSB-first; store MSB-first.
      for (int i = 0; i < 8; i++) {
        msg.ext[i] = p[off + 7 - i];
      }
      msg.ext_valid = true;
      off += 8;
    }
  }

  if (msg.type == FRAME_CMD && !msg.sec && len > off) {
    msg.cmd_id = p[off];
    if (msg.cmd_id == 0x01 && len > off + 1) {  // Association Request
      msg.cap = p[off + 1];
      msg.cap_valid = true;
    }
  } else if (msg.type == FRAME_DATA && !msg.sec && len >= off + 8) {
    // Zigbee NWK header is unencrypted even when NWK payload is secured.
    uint16_t nwk_fcf = p[off] | (p[off + 1] << 8);
    uint8_t nwk_type = nwk_fcf & 0x3;
    uint8_t nwk_ver = (nwk_fcf >> 2) & 0xF;
    if ((nwk_type == 0 || nwk_type == 1) && nwk_ver == 2) {
      msg.nwk_src = p[off + 4] | (p[off + 5] << 8);
      msg.nwk_src_valid = true;
      bool dst_ieee = ((nwk_fcf >> 11) & 0x1) != 0;
      bool src_ieee = ((nwk_fcf >> 12) & 0x1) != 0;
      int eoff = off + 8 + (dst_ieee ? 8 : 0);
      if (src_ieee && !msg.ext_valid && len >= eoff + 8) {
        for (int i = 0; i < 8; i++) {
          msg.ext[i] = p[eoff + 7 - i];
        }
        msg.ext_valid = true;
      }
    }
  }

  // Release the RX buffer slot back to the driver, then immediately re-arm
  // receive. RX-only: no esp_ieee802154_transmit() anywhere.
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

static const char *cmd_subtype_str(uint8_t id) {
  switch (id) {
    case 0x01: return "ASSOC_RQ";
    case 0x02: return "ASSOC_RS";
    case 0x03: return "DISASSOC";
    case 0x04: return "DATA_RQ";
    case 0x05: return "PAN_CONF";
    case 0x06: return "ORPHAN";
    case 0x07: return "BCN_REQ";
    case 0x08: return "COORD_RA";
    case 0x09: return "GTS_REQ";
    default:   return "-";
  }
}

static void emit_frame_line(const frame_msg_t *m) {
  char src[8], dst[8], pan[8], ext[18];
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
  if (m->pan_valid) {
    snprintf(pan, sizeof(pan), "0x%04x", m->pan);
  } else {
    snprintf(pan, sizeof(pan), "?");
  }
  if (m->ext_valid) {
    snprintf(ext, sizeof(ext), "%02x%02x%02x%02x%02x%02x%02x%02x",
             m->ext[0], m->ext[1], m->ext[2], m->ext[3],
             m->ext[4], m->ext[5], m->ext[6], m->ext[7]);
  } else {
    snprintf(ext, sizeof(ext), "?");
  }

  const char *sub = (m->type == FRAME_CMD && !m->sec)
                        ? cmd_subtype_str(m->cmd_id)
                        : (m->sec ? "SEC" : "-");

  char nwk_src[8], cap_str[6];
  if (m->nwk_src_valid) {
    snprintf(nwk_src, sizeof(nwk_src), "0x%04x", m->nwk_src);
  } else {
    snprintf(nwk_src, sizeof(nwk_src), "?");
  }
  if (m->cap_valid) {
    cap_str[0] = (m->cap & 0x02) ? 'F' : 'R';
    cap_str[1] = (m->cap & 0x04) ? 'M' : 'B';
    cap_str[2] = (m->cap & 0x08) ? 'I' : 'S';
    cap_str[3] = 0;
  } else {
    snprintf(cap_str, sizeof(cap_str), "-");
  }

  char line[128];
  snprintf(line, sizeof(line), "F,%d,%s,%s,%s,%d,%u,%s,%u,%u,%s,%s,%s,%s\n",
           m->channel, frame_type_str(m->type), src, dst, m->rssi, m->lqi,
           pan, (unsigned)m->len, (unsigned)m->seq, sub, ext, nwk_src, cap_str);
  uart_line(line);
}

// ---------------------------------------------------------------------------
// Role command from the deck.
//
// The UART link is bidirectional: the deck's TX is GPIO43, which is the C6's
// GPIO19 = UART RX. So in sniffer role the deck can still talk to the C6 --
// which matters because the control channel (the other way round) does NOT
// exist here: it rides on the eppp/PPP link, and in sniffer role there is no
// PPP server.
//
// The deck sends "# role=gateway" to bring the C6 back to being a network
// gateway. The C6 persists the flag and reboots into that role.
// ---------------------------------------------------------------------------
static bool s_auto_scan = false;
static TickType_t s_last_hop = 0;

static void poll_role_command(void)
{
  static char line[48];
  static int len = 0;

  size_t buffered = 0;
  uart_get_buffered_data_len(SNIFF_UART_PORT, &buffered);
  while (buffered > 0) {
    uint8_t c = 0;
    int n = uart_read_bytes(SNIFF_UART_PORT, &c, 1, 0);
    if (n != 1) break;
    if (buffered > 0) buffered--;
    if (c == '\n' || c == '\r') {
      if (len > 0) {
        line[len] = 0;
        ESP_LOGW(TAG, "UART command from the deck: '%s'", line);
        if (strncmp(line, "# role=", 7) == 0) {
          if (strcmp(line + 7, "gateway") == 0) {
            ESP_LOGW(TAG, "deck asked for the gateway role; rebooting");
            uart_line("# switching to gateway\n");
            vTaskDelay(pdMS_TO_TICKS(100));
            c6_mode_set(C6_MODE_GATEWAY);
            esp_restart();
          } else if (strcmp(line + 7, "sniffer") == 0) {
            ESP_LOGW(TAG, "deck confirmed the sniffer role");
            uart_line("# role=sniffer\n");
          }
        } else if (strcmp(line, "# ch +") == 0) {
          s_auto_scan = false;
          hop_channel();
        } else if (strcmp(line, "# ch -") == 0) {
          s_auto_scan = false;
          int ch = esp_ieee802154_get_channel() - 1;
          if (ch < CH_MIN) ch = CH_MAX;
          set_channel(ch);
        } else if (strncmp(line, "# ch ", 5) == 0) {
          s_auto_scan = false;
          int ch = atoi(line + 5);
          set_channel(ch);
        } else if (strcmp(line, "# scan on") == 0) {
          s_auto_scan = true;
          s_last_hop = xTaskGetTickCount();
          uart_line("# scan=on\n");
        } else if (strcmp(line, "# scan off") == 0) {
          s_auto_scan = false;
          uart_line("# scan=off\n");
        }
        len = 0;
      }
    } else if (len < (int)sizeof(line) - 1) {
      line[len++] = (char)c;
    } else {
      len = 0;
    }
  }
}

void c6_sniffer_run(void) {
  uart_init();
  boot_btn_init();
  vTaskDelay(pdMS_TO_TICKS(20));

  s_frame_queue = xQueueCreate(16, sizeof(frame_msg_t));

  esp_ieee802154_enable();
  esp_ieee802154_set_channel(SNIFF_CHANNEL);
  esp_ieee802154_set_promiscuous(true);
  esp_ieee802154_set_rx_when_idle(true);
  esp_ieee802154_receive();
  uart_line("\n# sniffer started\n");
  // Announce the role so the deck can tell "the C6 is in the other role"
  // from "the C6 is dead". The deck's role flag lives on the deck, the C6's
  // on the C6, and nothing synchronises them automatically (the control
  // channel rides on eppp and does not exist in sniffer role).
  uart_line("# role=sniffer\n");
  ESP_LOGI(TAG, "sniffer role: 802.15.4 promiscuous on ch%d, UART TX=GPIO%d RX=GPIO%d",
           SNIFF_CHANNEL, SNIFF_UART_TX_PIN, SNIFF_UART_RX_PIN);

  TickType_t last_summary = xTaskGetTickCount();
  int prev_btn = 1;             // idle level (active-low)
  int summary_count = 0;
  while (1) {
    frame_msg_t msg;
    if (xQueueReceive(s_frame_queue, &msg, pdMS_TO_TICKS(50)) == pdTRUE) {
      emit_frame_line(&msg);
    }

    // BOOT button: hop to the next channel on a press edge. Polled every loop
    // (~50 ms), which is plenty for a manual press.
    int cur_btn = gpio_get_level(BOOT_BTN_GPIO);
    if (prev_btn == 1 && cur_btn == 0) {
      hop_channel();
    }
    prev_btn = cur_btn;

    // A role or channel command from the deck.
    poll_role_command();

    TickType_t now = xTaskGetTickCount();
    if (s_auto_scan && (now - s_last_hop) >= pdMS_TO_TICKS(250)) {
      s_last_hop = now;
      hop_channel();
    }
    if ((now - last_summary) >= pdMS_TO_TICKS(1000)) {
      last_summary = now;
      char s[48];
      // The C6 does not count unique devices (the S3 derives that from its
      // device table) -> 0.
      snprintf(s, sizeof(s), "S,%lu,0,%d\n",
               (unsigned long)g_total, esp_ieee802154_get_channel());
      uart_line(s);
      if ((++summary_count % 2) == 0) {
        uart_line("# role=sniffer\n");
      }
    }
  }
}
