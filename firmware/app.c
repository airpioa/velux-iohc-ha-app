/***************************************************************************//**
 * @file app.c
 * @brief 2.4 GHz io-homecontrol 1-Way controller (blind + skylight) for the
 *        Seeed Studio XIAO MG24 (EFR32MG24B220F1536IM48), built on RAILtest.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Credits:
 * - Developed with Google Antigravity (AGY) powered by Gemini.
 * - 1-Way MAC transformation (iohc_checksum_step / iohc_create_1w_hmac)
 *   adapted from rspaargaren/iohomecontrol (Apache-2.0).
 *
 * Layout:
 *   1. Helpers ............ CRC-16/KERMIT, Z2xZ8 nibble inversion
 *   2. RX capture ......... packet-mode burst dump + FIFO stream decoder
 *   3. TX engine .......... 1000 us beacon grid, LPM / non-LPM sub-bursts
 *   4. Crypto ............. AES-128, 1-Way MAC, key-transfer unwrap
 *   5. Flash NVM .......... wear-leveled device state + transfer key slot
 *   6. Device logic / CLI . `velux ...` command
 *   7. app_init / app_process_action
 ******************************************************************************/
#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "em_device.h"
#include "em_core.h"
#include "sl_gpio.h"
#include "sl_cli.h"
#include "rail.h"
#include "app_common.h"
#include "response_print.h"

#if defined(__has_include)
  #if __has_include("velux_secrets.h")
    #include "velux_secrets.h"
  #endif
#endif

// RAILtest globals used by this module
extern RAIL_DataConfig_t railDataConfig;
extern bool rxFifoManual;

static void velux_on_rx_valid_frame(const uint8_t *psdu, uint16_t len);
static uint16_t g_velux_rx_channel;
static bool     g_velux_scan_mode = false;
static uint32_t g_last_hop_ms = 0;
static uint32_t g_tx_done_count;
static uint32_t g_rx_crc_ok_count;

// XIAO MG24 onboard user LED: PA07 (active-low: 0 = ON, 1 = OFF)
static const sl_gpio_t k_user_led = { .port = SL_GPIO_PORT_A, .pin = 7 };
static bool     g_led_on = false;
static uint32_t g_led_off_at_us = 0;

static void velux_led_init(void)
{
  sl_gpio_set_pin_mode(&k_user_led, SL_GPIO_MODE_PUSH_PULL, 1); // OFF
  g_led_on = false;
}

static void velux_led_pulse(uint32_t duration_ms)
{
  sl_gpio_clear_pin(&k_user_led); // ON (active-low)
  g_led_on = true;
  g_led_off_at_us = RAIL_GetTime() + duration_ms * 1000UL;
}

static void velux_led_service(void)
{
  if (g_led_on && (int32_t)(RAIL_GetTime() - g_led_off_at_us) >= 0) {
    sl_gpio_set_pin(&k_user_led); // OFF (active-low)
    g_led_on = false;
  }
}

// =============================================================================
// XIAO MG24 Sense onboard LSM6DS3TR-C IMU (bit-banged I2C: PD5=PWR, PB2=SDA, PB3=SCL)
// =============================================================================
static const sl_gpio_t k_imu_en  = { .port = SL_GPIO_PORT_D, .pin = 5 };
static sl_gpio_t g_imu_sda = { .port = SL_GPIO_PORT_B, .pin = 2 };
static sl_gpio_t g_imu_scl = { .port = SL_GPIO_PORT_B, .pin = 3 };
static uint8_t   g_imu_addr = 0x6A;
static bool      g_imu_ok = false;
static uint32_t  g_last_sensor_ms = 0;

static void i2c_delay(void)
{
  for (volatile int i = 0; i < 600; i++) {
  }
}

static inline void sda_low(void)  { sl_gpio_clear_pin(&g_imu_sda); }
static inline void sda_high(void) { sl_gpio_set_pin(&g_imu_sda); }
static inline void scl_low(void)  { sl_gpio_clear_pin(&g_imu_scl); }
static inline void scl_high(void) { sl_gpio_set_pin(&g_imu_scl); }
static inline bool sda_read(void) { return ((GPIO->P[g_imu_sda.port].DIN >> g_imu_sda.pin) & 1U) != 0U; }

static void i2c_start(void)
{
  sda_high(); scl_high(); i2c_delay();
  sda_low();  i2c_delay();
  scl_low();  i2c_delay();
}

static void i2c_stop(void)
{
  sda_low();  i2c_delay();
  scl_high(); i2c_delay();
  sda_high(); i2c_delay();
}

static bool i2c_write_byte(uint8_t b)
{
  for (int i = 7; i >= 0; i--) {
    if ((b >> i) & 1U) sda_high(); else sda_low();
    i2c_delay();
    scl_high(); i2c_delay();
    scl_low();  i2c_delay();
  }
  sda_high(); i2c_delay();
  scl_high(); i2c_delay();
  bool ack = !sda_read();
  scl_low();  i2c_delay();
  return ack;
}

static uint8_t i2c_read_byte(bool ack)
{
  uint8_t b = 0;
  sda_high();
  for (int i = 7; i >= 0; i--) {
    i2c_delay();
    scl_high(); i2c_delay();
    if (sda_read()) b |= (uint8_t)(1U << i);
    scl_low();
  }
  if (ack) sda_low(); else sda_high();
  i2c_delay();
  scl_high(); i2c_delay();
  scl_low();  sda_high();
  return b;
}

static bool imu_write_reg(uint8_t reg, uint8_t val)
{
  i2c_start();
  bool ok = i2c_write_byte((uint8_t)(g_imu_addr << 1)) && i2c_write_byte(reg) && i2c_write_byte(val);
  i2c_stop();
  return ok;
}

static bool imu_read_regs(uint8_t reg, uint8_t *buf, uint8_t len)
{
  i2c_start();
  if (!i2c_write_byte((uint8_t)(g_imu_addr << 1)) || !i2c_write_byte(reg)) {
    i2c_stop();
    return false;
  }
  i2c_start();
  if (!i2c_write_byte((uint8_t)((g_imu_addr << 1) | 1U))) {
    i2c_stop();
    return false;
  }
  for (uint8_t i = 0; i < len; i++) {
    buf[i] = i2c_read_byte(i + 1U < len);
  }
  i2c_stop();
  return true;
}

static void velux_imu_init(void)
{
  sl_gpio_set_pin_mode(&k_imu_en, SL_GPIO_MODE_PUSH_PULL, 1);

  uint32_t t0 = RAIL_GetTime();
  while ((uint32_t)(RAIL_GetTime() - t0) < 50000UL) {
  }

  static const uint8_t k_cfg[4][3] = {
    { SL_GPIO_PORT_B, 2, 3 }, // PB2=SDA, PB3=SCL
    { SL_GPIO_PORT_B, 3, 2 }, // PB3=SDA, PB2=SCL
    { SL_GPIO_PORT_C, 4, 5 }, // PC4=SDA, PC5=SCL
    { SL_GPIO_PORT_C, 5, 4 }, // PC5=SDA, PC4=SCL
  };
  static const uint8_t k_addrs[2] = { 0x6A, 0x6B };
  g_imu_ok = false;

  for (int p = 0; p < 4 && !g_imu_ok; p++) {
    g_imu_sda.port = k_cfg[p][0];
    g_imu_sda.pin  = k_cfg[p][1];
    g_imu_scl.port = k_cfg[p][0];
    g_imu_scl.pin  = k_cfg[p][2];
    sl_gpio_set_pin_mode(&g_imu_sda, SL_GPIO_MODE_WIRED_AND_PULLUP, 1);
    sl_gpio_set_pin_mode(&g_imu_scl, SL_GPIO_MODE_WIRED_AND_PULLUP, 1);
    for (int a = 0; a < 2 && !g_imu_ok; a++) {
      g_imu_addr = k_addrs[a];
      uint8_t who = 0;
      if (imu_read_regs(0x0F, &who, 1) && (who == 0x69 || who == 0x6A || who == 0x6C)) {
        imu_write_reg(0x10, 0x40); // CTRL1_XL: 104 Hz, +-2g
        imu_write_reg(0x11, 0x40); // CTRL2_G:  104 Hz, +-250 dps
        g_imu_ok = true;
      }
    }
  }
}

static int32_t velux_read_die_temp_c10(void)
{
  // EFR32MG24 EMU->TEMP: TEMP is integer Kelvin, TEMPLSB is quarter-Kelvin (0..3)
  uint32_t temp_i = (EMU->TEMP & _EMU_TEMP_TEMP_MASK) >> _EMU_TEMP_TEMP_SHIFT;
  uint32_t temp_f = (EMU->TEMP & _EMU_TEMP_TEMPLSB_MASK) >> _EMU_TEMP_TEMPLSB_SHIFT;
  return ((int32_t)temp_i * 10 + ((int32_t)temp_f * 10) / 4) - 2731;
}

static void velux_print_sensors_json(void)
{
  int32_t die10 = velux_read_die_temp_c10();
  int32_t die_abs = (die10 < 0) ? -die10 : die10;
  uint32_t uptime_s = RAIL_GetTime() / 1000000UL;
  int32_t rssi_qdbm = RAIL_GetRssi(railHandle, false);
  int32_t rssi_dbm = (rssi_qdbm == RAIL_RSSI_INVALID) ? -128 : (rssi_qdbm / 4);

  if (!g_imu_ok) {
    printf("{\"event\":\"velux_sensors\",\"die_temp_c\":%s%ld.%ld,\"uptime_s\":%lu,"
           "\"tx_count\":%lu,\"rx_crc_ok\":%lu,\"rssi_dbm\":%ld,\"channel\":%u,\"imu_ok\":false}\n",
           (die10 < 0) ? "-" : "", (long)(die_abs / 10), (long)(die_abs % 10),
           (unsigned long)uptime_s, (unsigned long)g_tx_done_count,
           (unsigned long)g_rx_crc_ok_count, (long)rssi_dbm,
           (unsigned int)g_velux_rx_channel);
    return;
  }
  uint8_t raw[14];
  if (!imu_read_regs(0x20, raw, 14)) {
    printf("{\"event\":\"velux_sensors\",\"die_temp_c\":%s%ld.%ld,\"uptime_s\":%lu,"
           "\"tx_count\":%lu,\"rx_crc_ok\":%lu,\"rssi_dbm\":%ld,\"channel\":%u,\"imu_ok\":false}\n",
           (die10 < 0) ? "-" : "", (long)(die_abs / 10), (long)(die_abs % 10),
           (unsigned long)uptime_s, (unsigned long)g_tx_done_count,
           (unsigned long)g_rx_crc_ok_count, (long)rssi_dbm,
           (unsigned int)g_velux_rx_channel);
    return;
  }
  int16_t rt = (int16_t)(((uint16_t)raw[1]  << 8) | raw[0]);
  int16_t rgx = (int16_t)(((uint16_t)raw[3]  << 8) | raw[2]);
  int16_t rgy = (int16_t)(((uint16_t)raw[5]  << 8) | raw[4]);
  int16_t rgz = (int16_t)(((uint16_t)raw[7]  << 8) | raw[6]);
  int16_t rax = (int16_t)(((uint16_t)raw[9]  << 8) | raw[8]);
  int16_t ray = (int16_t)(((uint16_t)raw[11] << 8) | raw[10]);
  int16_t raz = (int16_t)(((uint16_t)raw[13] << 8) | raw[12]);

  int32_t t10 = 250 + ((int32_t)rt * 10) / 16;
  int32_t ax_mg = ((int32_t)rax * 61) / 1000;
  int32_t ay_mg = ((int32_t)ray * 61) / 1000;
  int32_t az_mg = ((int32_t)raz * 61) / 1000;
  int32_t gx10 = ((int32_t)rgx * 875) / 10000;
  int32_t gy10 = ((int32_t)rgy * 875) / 10000;
  int32_t gz10 = ((int32_t)rgz * 875) / 10000;

  int32_t ta = (t10 < 0) ? -t10 : t10;
  int32_t gxa = (gx10 < 0) ? -gx10 : gx10;
  int32_t gya = (gy10 < 0) ? -gy10 : gy10;
  int32_t gza = (gz10 < 0) ? -gz10 : gz10;

  printf("{\"event\":\"velux_sensors\",\"die_temp_c\":%s%ld.%ld,\"uptime_s\":%lu,"
         "\"tx_count\":%lu,\"rx_crc_ok\":%lu,\"rssi_dbm\":%ld,\"channel\":%u,\"imu_ok\":true,"
         "\"temp_c\":%s%ld.%ld,"
         "\"ax_mg\":%ld,\"ay_mg\":%ld,\"az_mg\":%ld,"
         "\"gx_dps\":%s%ld.%ld,\"gy_dps\":%s%ld.%ld,\"gz_dps\":%s%ld.%ld}\n",
         (die10 < 0) ? "-" : "", (long)(die_abs / 10), (long)(die_abs % 10),
         (unsigned long)uptime_s, (unsigned long)g_tx_done_count,
         (unsigned long)g_rx_crc_ok_count, (long)rssi_dbm,
         (unsigned int)g_velux_rx_channel,
         (t10 < 0) ? "-" : "", (long)(ta / 10), (long)(ta % 10),
         (long)ax_mg, (long)ay_mg, (long)az_mg,
         (gx10 < 0) ? "-" : "", (long)(gxa / 10), (long)(gxa % 10),
         (gy10 < 0) ? "-" : "", (long)(gya / 10), (long)(gya % 10),
         (gz10 < 0) ? "-" : "", (long)(gza / 10), (long)(gza % 10));
}

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------
#define BURST_BUFFER_SIZE           (64 * 1024)   // RX capture RAM buffer
#define BURST_IDLE_TIMEOUT_US       120000UL      // 120 ms silence = end of burst
#define FIFO_STREAM_CAPTURE_BYTES   12000UL       // ~384 ms continuous capture
#define FIFO_STAGE2_RESYNC_BYTES    5500UL        // re-arm RX after Stage 1

#define VELUX_TX_POWER_DDBM         200           // +20 dBm (EFR32MG24B220 max)
#define VELUX_DEFAULT_BURSTS        5U            // channel repetitions per stage

// Channels: base 2425 MHz, 5 MHz spacing -> 2425 / 2450 / 2475 MHz
static const uint16_t VELUX_CHANNELS[3] = { 0, 5, 10 };

// Direct register addresses (EFR32xG24 non-secure aliases).
// Host unit tests (tests/host) provide their own definitions.
#ifndef VELUX_HOST_TEST
#define REG_FRC_FCD0      (*(volatile uint32_t *)0xB8004108UL)
#define REG_FRC_FCD1      (*(volatile uint32_t *)0xB800410CUL)
#define REG_FRC_FCD2      (*(volatile uint32_t *)0xB8004110UL)
#define REG_FRC_FCD3      (*(volatile uint32_t *)0xB8004114UL)
#define REG_MODEM_CTRL1   (*(volatile uint32_t *)0xB8014050UL)
#define REG_MODEM_SYNC0   (*(volatile uint32_t *)0xB8014078UL)
#define REG_MODEM_SYNC1   (*(volatile uint32_t *)0xB801407CUL)
#define REG_MODEM_TIMING  (*(volatile uint32_t *)0xB8014080UL)
#endif

// -----------------------------------------------------------------------------
// RX capture state
// -----------------------------------------------------------------------------
typedef struct __attribute__((packed)) {
  uint32_t timestamp_us;
  int8_t   rssi;
  uint8_t  lqi;
  uint16_t length;
  uint8_t  packet_status;
  uint8_t  sub_phy_id;
  int16_t  freq_offset;
  uint16_t channel;
} BurstPacketHeader_t;

static uint8_t  g_burst_buffer[BURST_BUFFER_SIZE];
static uint32_t g_burst_write_idx = 0;
static uint32_t g_burst_packet_count = 0;
static bool     g_burst_in_progress = false;
static bool     g_burst_overflow = false;
static uint32_t g_last_rx_time = 0;

// =============================================================================
// 1. Helpers
// =============================================================================

// CRC-16/KERMIT (poly 0x8408 reflected, init 0x0000)
static uint16_t kermit_crc16(const uint8_t *data, uint16_t len)
{
  uint16_t crc = 0x0000;
  for (uint16_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      crc = (uint16_t)((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
    }
  }
  return crc;
}

// Undo the Z2 x Z8 symbol permutation for a receiver locked at phase P
static inline uint8_t inv_nibble(uint8_t n, uint8_t P)
{
  return (uint8_t)((((n + 8 - (P & 7)) & 7) | ((n ^ P) & 8)));
}

static inline uint8_t get_nibble(const uint8_t *buf, uint32_t nib_idx)
{
  return (nib_idx & 1) ? ((buf[nib_idx >> 1] >> 4) & 0x0f)
                       : (buf[nib_idx >> 1] & 0x0f);
}

static void decode_bytes(const uint8_t *buf, uint32_t first_nib, uint8_t P,
                         uint8_t *out, uint16_t len)
{
  for (uint16_t b = 0; b < len; b++) {
    uint8_t n0 = get_nibble(buf, first_nib + 2U * b);
    uint8_t n1 = get_nibble(buf, first_nib + 2U * b + 1U);
    out[b] = (uint8_t)(inv_nibble(n0, P) | (inv_nibble(n1, P) << 4));
  }
}

static void print_hex_line(const uint8_t *data, uint16_t len)
{
  for (uint16_t i = 0; i < len; i++) {
    printf("%02x ", data[i]);
  }
  printf("\n");
}

// Command / pairing frames are 10..36 bytes; 5-byte frames are wake-up beacons
static inline bool is_command_len(uint8_t phr)
{
  return phr >= 0x0A && phr <= 0x30;
}

static inline bool sfd_at(const uint8_t *buf, uint32_t nib, uint8_t P)
{
  return inv_nibble(get_nibble(buf, nib), P) == 6
         && inv_nibble(get_nibble(buf, nib + 1), P) == 5;
}

static uint32_t preamble_run(const uint8_t *buf, uint32_t nib, uint8_t P)
{
  uint32_t n = 0;
  while ((nib - 1 >= n) && (get_nibble(buf, nib - 1 - n) == P)) {
    n++;
  }
  return n;
}

// =============================================================================
// 2. RX capture
// =============================================================================

// Packet-mode burst dump (diagnostic): prints every captured packet with
// timing / RSSI / LQI, plus any frame decodable via a preamble+SFD search.
static void dump_burst_over_serial(void)
{
  if (g_burst_packet_count == 0) {
    return;
  }

  printf("\n--- BURST CAPTURE DUMP START (count=%lu, bytes=%lu, ovf=%d) ---\n",
         (unsigned long)g_burst_packet_count,
         (unsigned long)g_burst_write_idx,
         g_burst_overflow ? 1 : 0);

  uint32_t offset = 0;
  uint32_t first_t = 0;

  for (uint32_t i = 0; i < g_burst_packet_count && offset < g_burst_write_idx; i++) {
    const BurstPacketHeader_t *hdr = (const BurstPacketHeader_t *)&g_burst_buffer[offset];
    offset += sizeof(BurstPacketHeader_t);
    if (i == 0) {
      first_t = hdr->timestamp_us;
    }
    const uint8_t *payload = &g_burst_buffer[offset];
    offset += hdr->length;

    printf("[%03lu] +%4ld ms | ch:%2u | rssi:%4d | lqi:%3u | st:%02x | len:%2u | ",
           (unsigned long)i, (long)((hdr->timestamp_us - first_t) / 1000),
           hdr->channel, hdr->rssi, hdr->lqi, hdr->packet_status, hdr->length);
    print_hex_line(payload, hdr->length);

    // Case 1: hardware locked directly on SFD 0x56 (PHR at byte 0)
    uint32_t nib = 4;
    if (hdr->length >= 4) {
      uint8_t phr = payload[0];
      if (phr >= 3 && phr <= 120 && (uint16_t)(1 + phr) <= hdr->length
          && kermit_crc16(&payload[1], phr) == 0) {
        printf("  ==> [CRC-OK] off=0 P=0 PHR=%02x PSDU: ", phr);
        print_hex_line(&payload[1], phr);
        if (is_command_len(phr)) {
          velux_on_rx_valid_frame(&payload[1], phr);
        }
        nib = 2U * (1U + phr) + 4U;
      }
    }

    // Case 2: preamble + inverted SFD at any nibble alignment / phase
    uint32_t total_nibs = (uint32_t)hdr->length * 2U;
    while (nib + 1 < total_nibs) {
      uint8_t P = get_nibble(payload, nib - 1);
      if (preamble_run(payload, nib, P) >= 4 && sfd_at(payload, nib, P)
          && nib + 4 <= total_nibs) {
        uint8_t phr;
        decode_bytes(payload, nib + 2, P, &phr, 1);
        uint32_t remaining = (total_nibs - (nib + 4)) / 2;
        if (phr >= 3 && phr <= 128 && remaining >= phr) {
          uint8_t psdu[128];
          decode_bytes(payload, nib + 4, P, psdu, phr);
          if (kermit_crc16(psdu, phr) == 0) {
            printf("  ==> [CRC-OK] off=%lu align=%lu P=%u PHR=%02x PSDU: ",
                   (unsigned long)(nib / 2), (unsigned long)(nib % 2), P, phr);
            print_hex_line(psdu, phr);
            if (is_command_len(phr)) {
              velux_on_rx_valid_frame(psdu, phr);
            }
            nib += 2U + 2U * (1U + phr);
            continue;
          }
        }
      }
      nib++;
    }
  }

  printf("--- BURST CAPTURE DUMP END ---\n\n");
}

// FIFO stream decoder (raw demodulator stream, 32 us per byte). Used quietly
// in the background to follow wall-switch presses for rolling-counter sync,
// and verbosely while armed in pairing mode.
static void dump_fifo_stream_over_serial(bool verbose)
{
  if (g_burst_write_idx == 0) {
    return;
  }

  if (verbose) {
    printf("\n--- FIFO STREAM CAPTURE DUMP START (ch=%u, bytes=%lu, duration_ms=%lu, ovf=%d) ---\n",
           (unsigned int)g_velux_rx_channel,
           (unsigned long)g_burst_write_idx,
           (unsigned long)((g_burst_write_idx * 32UL) / 1000UL),
           g_burst_overflow ? 1 : 0);
  }

  const uint8_t *buf = g_burst_buffer;
  uint32_t total_nibs = g_burst_write_idx * 2U;
  uint32_t total_crc_ok = 0;
  uint32_t total_cmd = 0;
  bool printed_first_beacon = false;

  // Pass 1: preamble-locked frames (commands, plus beacons when verbose)
  uint32_t nib = 4;
  while (nib + 1 < total_nibs) {
    uint8_t P = get_nibble(buf, nib - 1);
    if (preamble_run(buf, nib, P) >= 4 && sfd_at(buf, nib, P) && nib + 4 <= total_nibs) {
      uint8_t phr;
      decode_bytes(buf, nib + 2, P, &phr, 1);
      uint32_t remaining = (total_nibs - (nib + 4)) / 2;
      if (phr >= 3 && phr <= 48 && remaining >= phr && (verbose || is_command_len(phr))) {
        uint8_t psdu[48];
        decode_bytes(buf, nib + 4, P, psdu, phr);
        if (kermit_crc16(psdu, phr) == 0) {
          bool is_cmd = is_command_len(phr);
          if (verbose) {
            bool print_it = is_cmd;
            if (!is_cmd && phr == 0x05 && psdu[0] == 0x00 && psdu[1] == 0x00 && psdu[2] <= 0x6A) {
              // Only print first / last few wake-up beacons to keep output short
              if (!printed_first_beacon || psdu[2] >= 0x68 || psdu[2] <= 0x08) {
                print_it = true;
                printed_first_beacon = true;
              }
            }
            if (print_it) {
              uint32_t off = nib / 2;
              total_crc_ok++;
              printf("[HOP] +%4lu.%01lu ms (off=%5lu align=%lu P=%2u) | [CRC-OK] PHR=%02x PSDU: ",
                     (unsigned long)((off * 32UL) / 1000UL),
                     (unsigned long)(((off * 32UL) % 1000UL) / 100UL),
                     (unsigned long)off, (unsigned long)(nib % 2), P, phr);
              print_hex_line(psdu, phr);
            }
          }
          if (is_cmd) {
            total_cmd++;
            if (verbose) {
              printf("  *** NEW COMMAND FRAME DETECTED! ***\n");
            }
            velux_on_rx_valid_frame(psdu, phr);
          }
          nib += 2U + 2U * (1U + phr);
          continue;
        }
      }
    }
    nib++;
  }

  // Pass 2: exhaustive search for command frames without a clean preamble
  // (all 16 phases, PSDU must start with 0x01). For any first nibble n0,
  // exactly one phase P satisfies inv_nibble(n0, P) == 6.
  uint32_t end_nib = (total_nibs > 24U) ? (total_nibs - 24U) : 0U;
  nib = 4;
  while (nib < end_nib) {
    uint8_t n0 = get_nibble(buf, nib);
    uint8_t P = (uint8_t)((n0 & 8U) | ((n0 + 2U) & 7U));
    if (inv_nibble(get_nibble(buf, nib + 1U), P) == 5U) {
      uint8_t hdr2[2];
      decode_bytes(buf, nib + 2U, P, hdr2, 2);   // PHR + first PSDU byte
      uint8_t phr = hdr2[0];
      if (is_command_len(phr) && hdr2[1] == 0x01
          && (nib + 4U + 2U * (uint32_t)phr <= total_nibs)) {
        uint8_t psdu[48];
        decode_bytes(buf, nib + 4U, P, psdu, phr);
        if (kermit_crc16(psdu, phr) == 0) {
          if (verbose) {
            uint32_t off = nib / 2U;
            printf("[EXHAUSTIVE] +%4lu.%01lu ms (off=%5lu align=%lu P=%2u) | [CRC-OK] PSDU: ",
                   (unsigned long)((off * 32UL) / 1000UL),
                   (unsigned long)(((off * 32UL) % 1000UL) / 100UL),
                   (unsigned long)off, (unsigned long)(nib % 2U), P);
            print_hex_line(psdu, phr);
          }
          velux_on_rx_valid_frame(psdu, phr);
          total_cmd++;
          total_crc_ok++;
          nib += 2U + 2U * (1U + phr);
          continue;
        }
      }
    }
    nib++;
  }

  if (verbose) {
    printf("--- SUMMARY: CRC-OK=%lu, NEW-COMMAND=%lu ---\n",
           (unsigned long)total_crc_ok, (unsigned long)total_cmd);
    printf("--- BURST CAPTURE DUMP END ---\n\n");
  }
}

// Re-arm FIFO stream RX with dual sync words (0x6A raw / 0x56 on-air)
static void fifo_rx_rearm(void)
{
  RAIL_Idle(railHandle, RAIL_IDLE_ABORT, true);
  RAIL_ResetFifo(railHandle, false, true);
  RAIL_StartRx(railHandle, channel, NULL);
  REG_MODEM_CTRL1  = 0x0052C207;   // DUALSYNC enabled
  REG_MODEM_SYNC0  = 0x6A;
  REG_MODEM_SYNC1  = 0x56;
  REG_MODEM_TIMING = 0x08A01145;
}

// =============================================================================
// 3. TX engine
// =============================================================================
// Every transmission on a channel is a countdown beacon train followed by
// 4 command windows, all on an exact 1000 us grid:
//   LPM     (147 ms): beacons cnt=106..0, windows at tick 107/120/133/146
//   non-LPM ( 47 ms): beacons cnt=7..0,   windows at tick 8/21/34/47
// Between windows: 4 ms silence, then a short cnt=7..0 countdown.

typedef struct {
  uint32_t ok_count;
  uint32_t err_count;
  uint32_t beacon_dur_us;
  uint32_t cmd_dur_us;
} TxDiag_t;

static TxDiag_t g_tx_diag;
static uint32_t g_tx_done_count = 0;
static uint32_t g_rx_crc_ok_count = 0;
static uint8_t  g_velux_2w_key[16];
static bool     g_velux_2w_key_valid = false;
static uint8_t  g_velux_2w_src[3] = { 0xAB, 0xCD, 0xEF };
static bool     g_velux_2w_copy_mode = false;
static uint8_t  g_velux_2w_copy_chal[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
static bool     g_velux_2w_copy_chal_valid = false;

// TX overrides: on-air SFD 0x56, and FCD0..3 without CRC generation so the
// software CRC-16/KERMIT at the end of the PSDU is sent unmodified. Some RAIL
// calls rewrite these registers, so they are re-applied before each step.
static inline void apply_tx_overrides(void)
{
  REG_MODEM_SYNC0 = 0x56;
  REG_FRC_FCD0 = 0x000040FF;
  REG_FRC_FCD1 = 0x000040FF;
  REG_FRC_FCD2 = 0x000040FF;
  REG_FRC_FCD3 = 0x000040FF;
}

static inline void restore_rx_fcd(void)
{
  REG_FRC_FCD0 = 0x00004000;
  REG_FRC_FCD1 = 0x00004CFF;
  REG_FRC_FCD2 = 0x00004100;
  REG_FRC_FCD3 = 0x00004DFF;
}

// Configure and start continuous 16-phase FIFO stream RX on 2425 MHz (ch 0).
// Used quietly in the background to follow physical wall switches and verbosely
// while armed for over-the-air pairing.
static void velux_start_fifo_rx(void)
{
  RAIL_Idle(railHandle, RAIL_IDLE_ABORT, true);
  railDataConfig.txMethod = PACKET_MODE;
  railDataConfig.rxMethod = FIFO_MODE;
  RAIL_ConfigData(railHandle, &railDataConfig);
  rxFifoManual = true;
  channel = g_velux_rx_channel;

  restore_rx_fcd();
  RAIL_SyncWordConfig_t rx_sync = { .syncWordBits = 8U, .syncWord1 = 0x6AUL, .syncWord2 = 0x56UL };
  RAIL_ConfigSyncWords(railHandle, &rx_sync);
  RAIL_SetFixedLength(railHandle, 4095);   // infinite-length raw stream
  RAIL_ResetFifo(railHandle, true, true);
  g_burst_write_idx = 0;
  g_burst_packet_count = 0;
  g_burst_in_progress = false;
  g_burst_overflow = false;
  fifo_rx_rearm();
}

// Transmit one frame (PHR + PSDU) starting exactly at t_target_us
static void tx_at_grid(uint16_t ch, const uint8_t *pkt, uint16_t len, uint32_t t_target_us)
{
  RAIL_Idle(railHandle, RAIL_IDLE_ABORT, true);
  apply_tx_overrides();
  RAIL_SetFixedLength(railHandle, len);
  apply_tx_overrides();
  RAIL_ResetFifo(railHandle, true, false);
  RAIL_WriteTxFifo(railHandle, pkt, len, true);

  while ((int32_t)(t_target_us - RAIL_GetTime()) > 0) {
  }
  apply_tx_overrides();
  uint32_t t0 = RAIL_GetTime();
  RAIL_StartTx(railHandle, ch, RAIL_TX_OPTION_REMOVE_CRC, NULL);

  // Wait for TX to start (max 500 us), then to finish (max 3 ms)
  while (!(RAIL_GetRadioState(railHandle) & RAIL_RF_STATE_TX)
         && ((uint32_t)(RAIL_GetTime() - t0) < 500UL)) {
  }
  if (RAIL_GetRadioState(railHandle) & RAIL_RF_STATE_TX) {
    g_tx_diag.ok_count++;
  } else {
    g_tx_diag.err_count++;
  }
  while ((RAIL_GetRadioState(railHandle) & RAIL_RF_STATE_TX)
         && ((uint32_t)(RAIL_GetTime() - t0) < 3000UL)) {
  }
  uint32_t dur_us = RAIL_GetTime() - t0;
  if (len == 6) {
    g_tx_diag.beacon_dur_us = dur_us;
  } else {
    g_tx_diag.cmd_dur_us = dur_us;
  }
}

// 6-byte wake-up beacon: 05 00 cnt_hi cnt_lo crc_lo crc_hi (all zero at cnt=0)
static void tx_beacon_tick(uint16_t ch, int cnt, uint32_t t_target_us)
{
  uint8_t pkt[6] = { 0x05, 0x00, (uint8_t)((cnt >> 8) & 0xFF), (uint8_t)(cnt & 0xFF), 0x00, 0x00 };
  if (cnt != 0) {
    uint16_t crc = kermit_crc16(&pkt[1], 3);
    pkt[4] = (uint8_t)(crc & 0xFF);
    pkt[5] = (uint8_t)(crc >> 8);
  }
  tx_at_grid(ch, pkt, 6, t_target_us);
}

static void tx_short_countdown(uint16_t ch, uint32_t t_origin, uint32_t first_tick)
{
  for (int s = 0; s <= 7; s++) {
    tx_beacon_tick(ch, 7 - s, t_origin + (first_tick + (uint32_t)s) * 1000UL);
  }
}

// One sub-burst on one channel. w_first is used for window 0 in LPM mode
// (CB2=0x20); w_rest (CB2=0x00) for all other windows.
static void tx_subburst(uint16_t ch, const uint8_t *w_first, const uint8_t *w_rest,
                        uint16_t pkt_len, bool lpm)
{
  uint32_t t_origin = RAIL_GetTime() + 500UL;
  uint32_t first_window;

  if (lpm) {
    for (int tick = 0; tick <= 106; tick++) {
      tx_beacon_tick(ch, 106 - tick, t_origin + (uint32_t)tick * 1000UL);
    }
    first_window = 107;
  } else {
    tx_short_countdown(ch, t_origin, 0);
    first_window = 8;
  }

  for (uint32_t w = 0; w < 4; w++) {
    uint32_t w_tick = first_window + w * 13UL;
    const uint8_t *pkt = (lpm && w == 0) ? w_first : w_rest;
    tx_at_grid(ch, pkt, pkt_len, t_origin + w_tick * 1000UL);
    if (w < 3) {
      tx_short_countdown(ch, t_origin, w_tick + 5UL);
    }
  }
}

static void build_window_pkt(uint8_t *pkt, const uint8_t *psdu, uint16_t psdu_len, uint8_t cb2)
{
  pkt[0] = (uint8_t)psdu_len;
  memcpy(&pkt[1], psdu, psdu_len);
  pkt[1 + 4] = cb2;
  uint16_t crc = kermit_crc16(&pkt[1], (uint16_t)(psdu_len - 2));
  pkt[1 + psdu_len - 2] = (uint8_t)(crc & 0xFF);
  pkt[1 + psdu_len - 1] = (uint8_t)(crc >> 8);
}

// Transmit a PSDU (10..36 bytes incl. CRC) across 2425/2450/2475 MHz,
// `bursts` times, as LPM or non-LPM sub-bursts.
static void velux_transmit(const uint8_t *psdu, uint16_t psdu_len, bool lpm, uint32_t bursts)
{
  if (psdu_len < 10 || psdu_len > 36) {
    return;
  }
  if (bursts == 0) {
    bursts = 1;
  }

  // RF switch: PB05=1 (power), PB04=0 (onboard antenna)
  sl_gpio_t rf_sw_pw  = { .port = SL_GPIO_PORT_B, .pin = 5 };
  sl_gpio_t rf_sw_sel = { .port = SL_GPIO_PORT_B, .pin = 4 };
  sl_gpio_set_pin_mode(&rf_sw_pw, SL_GPIO_MODE_PUSH_PULL, 1);
  sl_gpio_set_pin_mode(&rf_sw_sel, SL_GPIO_MODE_PUSH_PULL, 0);
  velux_led_init();

  RAIL_Idle(railHandle, RAIL_IDLE_ABORT, true);
  railDataConfig.txMethod = PACKET_MODE;
  railDataConfig.rxMethod = PACKET_MODE;
  RAIL_ConfigData(railHandle, &railDataConfig);
  rxFifoManual = false;
  RAIL_ResetFifo(railHandle, true, true);

  RAIL_SyncWordConfig_t tx_sync = { .syncWordBits = 8U, .syncWord1 = 0x56UL, .syncWord2 = 0x6AUL };
  RAIL_ConfigSyncWords(railHandle, &tx_sync);

  memset(&g_tx_diag, 0, sizeof(g_tx_diag));
  REG_MODEM_CTRL1 = 0x0052C007;   // single sync word
  apply_tx_overrides();

  RAIL_SetTxPowerDbm(railHandle, VELUX_TX_POWER_DDBM);
  RAIL_StateTransitions_t tx_trans = { .success = RAIL_RF_STATE_IDLE, .error = RAIL_RF_STATE_IDLE };
  RAIL_SetTxTransitions(railHandle, &tx_trans);

  uint16_t pkt_len = (uint16_t)(1 + psdu_len);
  uint8_t w_first[37], w_rest[37];
  build_window_pkt(w_first, psdu, psdu_len, lpm ? 0x20 : psdu[4]);
  build_window_pkt(w_rest, psdu, psdu_len, lpm ? 0x00 : psdu[4]);

  printf("\n[VELUX-TX] %s x%lu PSDU (%uB): ", lpm ? "LPM" : "non-LPM",
         (unsigned long)bursts, (unsigned int)psdu_len);
  print_hex_line(&w_rest[1], psdu_len);

  velux_led_pulse(120);

  uint32_t t_start = RAIL_GetTime();
  for (uint32_t b = 0; b < bursts; b++) {
    tx_subburst(VELUX_CHANNELS[b % 3], w_first, w_rest, pkt_len, lpm);
    if (b + 1 < bursts) {
      uint32_t t_pause = RAIL_GetTime();
      while ((uint32_t)(RAIL_GetTime() - t_pause) < 15000UL) {
      }
    }
  }
  uint32_t total_ms = (RAIL_GetTime() - t_start) / 1000UL;

  // Restore continuous 16-phase background RX so manual wall-switch presses
  // keep the rolling sequence counter synchronized after every command.
  velux_start_fifo_rx();

  g_tx_done_count++;
  printf("[VELUX-TX] done (count=%lu, total_ms=%lu, ok=%lu, err=%lu, bcn_us=%lu, cmd_us=%lu)\n",
         (unsigned long)g_tx_done_count, (unsigned long)total_ms,
         (unsigned long)g_tx_diag.ok_count, (unsigned long)g_tx_diag.err_count,
         (unsigned long)g_tx_diag.beacon_dur_us, (unsigned long)g_tx_diag.cmd_dur_us);
}

// =============================================================================
// 4. Crypto  /  5. Flash NVM
// =============================================================================

#if defined(VELUX_HAS_COMPILE_TIME_TRANSFER_KEY) && (VELUX_HAS_COMPILE_TIME_TRANSFER_KEY == 1)
static uint8_t g_velux_transfer_key[16] = VELUX_COMPILE_TIME_TRANSFER_KEY;
static bool    g_velux_transfer_key_valid = true;
#else
static uint8_t g_velux_transfer_key[16] = {0};
static bool    g_velux_transfer_key_valid = false;
#endif

static const uint8_t aes_sbox[256] = {
  0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
  0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
  0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
  0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
  0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
  0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
  0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
  0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
  0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
  0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
  0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
  0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
  0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
  0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
  0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
  0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static inline uint8_t aes_xtime(uint8_t x)
{
  return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b));
}

static void aes128_ecb_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
  static const uint8_t rcon[11] = {0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};
  uint8_t rk[176];
  memcpy(rk, key, 16);
  for (int i = 4; i < 44; i++) {
    uint8_t t0 = rk[(i - 1) * 4 + 0];
    uint8_t t1 = rk[(i - 1) * 4 + 1];
    uint8_t t2 = rk[(i - 1) * 4 + 2];
    uint8_t t3 = rk[(i - 1) * 4 + 3];
    if ((i & 3) == 0) {
      uint8_t a = aes_sbox[t1], b = aes_sbox[t2], c = aes_sbox[t3], d = aes_sbox[t0];
      t0 = (uint8_t)(a ^ rcon[i >> 2]);
      t1 = b;
      t2 = c;
      t3 = d;
    }
    rk[i * 4 + 0] = rk[(i - 4) * 4 + 0] ^ t0;
    rk[i * 4 + 1] = rk[(i - 4) * 4 + 1] ^ t1;
    rk[i * 4 + 2] = rk[(i - 4) * 4 + 2] ^ t2;
    rk[i * 4 + 3] = rk[(i - 4) * 4 + 3] ^ t3;
  }

  uint8_t s[16];
  memcpy(s, in, 16);
  for (int i = 0; i < 16; i++) s[i] ^= rk[i];
  for (int round = 1; round <= 10; round++) {
    for (int i = 0; i < 16; i++) s[i] = aes_sbox[s[i]];
    uint8_t t[16];
    for (int r = 0; r < 4; r++) {
      for (int c = 0; c < 4; c++) {
        t[r + 4 * c] = s[r + 4 * ((c + r) & 3)];
      }
    }
    memcpy(s, t, 16);
    if (round != 10) {
      for (int c = 0; c < 4; c++) {
        uint8_t *col = &s[4 * c];
        uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        col[0] = (uint8_t)(aes_xtime(a0) ^ (aes_xtime(a1) ^ a1) ^ a2 ^ a3);
        col[1] = (uint8_t)(a0 ^ aes_xtime(a1) ^ (aes_xtime(a2) ^ a2) ^ a3);
        col[2] = (uint8_t)(a0 ^ a1 ^ aes_xtime(a2) ^ (aes_xtime(a3) ^ a3));
        col[3] = (uint8_t)((aes_xtime(a0) ^ a0) ^ a1 ^ a2 ^ aes_xtime(a3));
      }
    }
    for (int i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];
  }
  memcpy(out, s, 16);
}

static void iohc_checksum_step(uint8_t frame_byte, uint8_t *chk1, uint8_t *chk2)
{
  uint8_t tmp = (uint8_t)(frame_byte ^ *chk2);
  uint8_t loc = (uint8_t)(((*chk1 & 0x7f) << 1) & 0xff);
  if (tmp >= 0x80) loc |= 1;
  if ((*chk1 & 0x80) == 0) {
    *chk1 = loc;
    *chk2 = (uint8_t)((tmp << 1) & 0xff);
  } else {
    *chk1 = (uint8_t)(loc ^ 0x55);
    *chk2 = (uint8_t)(((tmp << 1) ^ 0x5b) & 0xff);
  }
}

static void iohc_create_1w_hmac(uint8_t hmac[6], uint16_t seq_num, const uint8_t key[16],
                                const uint8_t *frame_data, uint8_t frame_len)
{
  uint8_t iv[16], out[16];
  memset(iv, 0, 16);
  uint8_t c1 = 0, c2 = 0;
  for (uint8_t i = 0; i < frame_len; i++) {
    iohc_checksum_step(frame_data[i], &c1, &c2);
    if (i < 8) iv[i] = frame_data[i];
  }
  for (uint8_t j = frame_len; j < 8; j++) {
    iv[j] = 0x55;
  }
  iv[8]  = c1;
  iv[9]  = c2;
  iv[10] = (uint8_t)((seq_num >> 8) & 0xFF);
  iv[11] = (uint8_t)(seq_num & 0xFF);
  iv[12] = iv[13] = iv[14] = iv[15] = 0x55;
  aes128_ecb_encrypt(key, iv, out);
  memcpy(hmac, out, 6);
}

// Symmetric 1-Way key wrap/unwrap: XORs in_key with AES-128-ECB(transfer_key, addr_iv)
// to encrypt a device key for TX 0x30 frames or decrypt an incoming RX 0x30 frame.
static void iohc_crypt_1w_key(const uint8_t node_addr[3], const uint8_t in_key[16], uint8_t out_key[16])
{
  uint8_t iv[16], ks[16];
  for (int i = 0; i < 15; i += 3) {
    iv[i + 0] = node_addr[0];
    iv[i + 1] = node_addr[1];
    iv[i + 2] = node_addr[2];
  }
  iv[15] = node_addr[0];
  aes128_ecb_encrypt(g_velux_transfer_key, iv, ks);
  for (int i = 0; i < 16; i++) {
    out_key[i] = (uint8_t)(in_key[i] ^ ks[i]);
  }
}

// -----------------------------------------------------------------------------
// Non-Volatile Flash Storage (Page at 0x0817C000: 127 wear-leveled device slots
// + Slot 127 at 0x0817FFC0 reserved for optional runtime 1-Way transfer key)
// -----------------------------------------------------------------------------
#ifndef VELUX_NVM_FLASH_PAGE_ADDR
#define VELUX_NVM_FLASH_PAGE_ADDR   0x0817C000UL
#endif
#define VELUX_NVM_SLOT_COUNT        16U           // 16 x 448B = 7168B wear-leveled slots
#define VELUX_NVM_TK_SLOT_ADDR      (VELUX_NVM_FLASH_PAGE_ADDR + 127U * 64U)
#define VELUX_NVM_MAGIC             0x564C5833UL  // "VLX3" (16-device format)
#define VELUX_TK_MAGIC              0x564C584BUL  // "VLXK"
#define VELUX_MAX_DEVICES           16U           // Slot 0 = blind, Slots 1..15 = skylights

typedef struct __attribute__((aligned(4))) {
  uint8_t  addr[3];          // 3-byte actuator/remote address
  uint8_t  pos;              // 0..100 (HA %: 0=closed, 100=open)
  uint8_t  key[16];          // 16-byte AES-128 key
  uint16_t seq;              // rolling counter
  uint16_t valid;            // 1 = paired/valid
} VeluxDevice_t;             // 24 bytes

typedef struct __attribute__((aligned(4))) {
  uint32_t      magic;       // +0x00: 0x564C5833 ("VLX3")
  uint32_t      generation;  // +0x04: 1, 2, 3...
  VeluxDevice_t devs[VELUX_MAX_DEVICES]; // +0x08..+0x187 (384 bytes)
  uint8_t       pad[52];     // +0x188..+0x1BB
  uint32_t      crc32;       // +0x1BC: kermit_crc16 of bytes 0..443
} VeluxNvmSlot_t;            // 448 bytes total (multiple of 64)

typedef struct __attribute__((aligned(4))) {
  uint32_t magic;            // +0x00: 0x564C584B ("VLXK")
  uint8_t  transfer_key[16]; // +0x04: 16-byte 1-Way transfer key
  uint8_t  pad[40];          // +0x14..+0x3B
  uint32_t crc32;            // +0x3C: kermit_crc16 of bytes 0..59
} VeluxTkSlot_t;             // 64 bytes total

static VeluxNvmSlot_t g_velux_nvm;
static uint32_t       g_velux_nvm_next_slot = 0;
static bool           g_velux_pair_mode = false;
static bool     g_velux_sniff_mode = false;
static uint16_t g_velux_rx_channel = 0;
static int            g_velux_pair_target = 1; // 0=blind, 1=skylight

#ifndef VELUX_HOST_TEST
static void velux_flash_wait_ready(void)
{
  uint32_t timeout = 2000000UL;
  while ((MSC->STATUS & (MSC_STATUS_BUSY | MSC_STATUS_PENDING)) && timeout > 0) {
    timeout--;
  }
}

static void velux_flash_erase_page(uintptr_t page_addr)
{
  CORE_DECLARE_IRQ_STATE;
  CORE_ENTER_CRITICAL();
  CMU->CLKEN1_SET = CMU_CLKEN1_MSC;
  MSC->LOCK = MSC_LOCK_LOCKKEY_UNLOCK;
  MSC->WRITECTRL_SET = MSC_WRITECTRL_WREN;
  MSC->ADDRB = (uint32_t)page_addr;
  MSC->WRITECMD = MSC_WRITECMD_ERASEPAGE;
  velux_flash_wait_ready();
  velux_flash_wait_ready();
  MSC->WRITECTRL_CLR = MSC_WRITECTRL_WREN;
  MSC->LOCK = MSC_LOCK_LOCKKEY_LOCK;
  CORE_EXIT_CRITICAL();
}

static void velux_flash_write_words(uintptr_t slot_addr, const void *buf, uint32_t num_bytes)
{
  const uint32_t *words = (const uint32_t *)buf;
  uint32_t num_words = num_bytes / 4U;

  CORE_DECLARE_IRQ_STATE;
  CORE_ENTER_CRITICAL();
  CMU->CLKEN1_SET = CMU_CLKEN1_MSC;
  MSC->LOCK = MSC_LOCK_LOCKKEY_UNLOCK;
  MSC->WRITECTRL_SET = MSC_WRITECTRL_WREN;

  for (uint32_t i = 0; i < num_words; i++) {
    velux_flash_wait_ready();
    MSC->ADDRB = (uint32_t)(slot_addr + (i * 4U));
    MSC->WDATA = words[i];
    velux_flash_wait_ready();
  }

  velux_flash_wait_ready();
  MSC->WRITECTRL_CLR = MSC_WRITECTRL_WREN;
  MSC->LOCK = MSC_LOCK_LOCKKEY_LOCK;
  CORE_EXIT_CRITICAL();
}

static void velux_flash_write_64b(uintptr_t slot_addr, const void *slot64)
{
  velux_flash_write_words(slot_addr, slot64, 64U);
}

#endif // VELUX_HOST_TEST (flash driver)

static void velux_tk_write_if_needed(void)
{
  if (!g_velux_transfer_key_valid) {
    return;
  }
  const VeluxTkSlot_t *tk_flash = (const VeluxTkSlot_t *)VELUX_NVM_TK_SLOT_ADDR;
  if (tk_flash->magic == 0xFFFFFFFFUL) {
    VeluxTkSlot_t tk;
    memset(&tk, 0, sizeof(tk));
    tk.magic = VELUX_TK_MAGIC;
    memcpy(tk.transfer_key, g_velux_transfer_key, 16);
    tk.crc32 = (uint32_t)kermit_crc16((const uint8_t *)&tk, 60);
    velux_flash_write_64b(VELUX_NVM_TK_SLOT_ADDR, &tk);
  }
}

static void velux_nvm_save(void)
{
  g_velux_nvm.magic = VELUX_NVM_MAGIC;
  g_velux_nvm.generation++;
  g_velux_nvm.crc32 = (uint32_t)kermit_crc16((const uint8_t *)&g_velux_nvm,
                                              (uint16_t)(sizeof(VeluxNvmSlot_t) - 4U));

  if (g_velux_nvm_next_slot >= VELUX_NVM_SLOT_COUNT) {
    velux_flash_erase_page(VELUX_NVM_FLASH_PAGE_ADDR);
    g_velux_nvm_next_slot = 0;
    velux_tk_write_if_needed();
  }

  uintptr_t slot_addr = VELUX_NVM_FLASH_PAGE_ADDR + g_velux_nvm_next_slot * sizeof(VeluxNvmSlot_t);
  velux_flash_write_words(slot_addr, &g_velux_nvm, (uint32_t)sizeof(VeluxNvmSlot_t));
  g_velux_nvm_next_slot++;
}

static void velux_nvm_init(void)
{
  // 1. Check if a runtime 1-Way transfer key is saved in Slot 127
  const VeluxTkSlot_t *tk_flash = (const VeluxTkSlot_t *)VELUX_NVM_TK_SLOT_ADDR;
  if (tk_flash->magic == VELUX_TK_MAGIC) {
    uint32_t tk_crc = (uint32_t)kermit_crc16((const uint8_t *)tk_flash, 60);
    if (tk_crc == tk_flash->crc32) {
      memcpy(g_velux_transfer_key, tk_flash->transfer_key, 16);
      g_velux_transfer_key_valid = true;
    }
  }

  // 2. Scan Slots 0..126 for the most recent valid device state slot
  const VeluxNvmSlot_t *flash_slots = (const VeluxNvmSlot_t *)VELUX_NVM_FLASH_PAGE_ADDR;
  int last_valid_idx = -1;

  for (uint32_t i = 0; i < VELUX_NVM_SLOT_COUNT; i++) {
    if (flash_slots[i].magic == 0xFFFFFFFFUL) {
      g_velux_nvm_next_slot = i;
      break;
    }
    if (flash_slots[i].magic == VELUX_NVM_MAGIC) {
      uint32_t crc = (uint32_t)kermit_crc16((const uint8_t *)&flash_slots[i],
                                            (uint16_t)(sizeof(VeluxNvmSlot_t) - 4U));
      if (crc == flash_slots[i].crc32) {
        last_valid_idx = (int)i;
        g_velux_nvm_next_slot = i + 1;
      }
    }
  }

  if (last_valid_idx >= 0) {
    memcpy(&g_velux_nvm, &flash_slots[last_valid_idx], sizeof(VeluxNvmSlot_t));
  } else {
    // Clean factory-blank state (zero personal keys or addresses)
    memset(&g_velux_nvm, 0, sizeof(VeluxNvmSlot_t));
    g_velux_nvm.magic = VELUX_NVM_MAGIC;
    g_velux_nvm.generation = 0;
    for (uint32_t d = 0; d < VELUX_MAX_DEVICES; d++) {
      g_velux_nvm.devs[d].seq = 1;
      g_velux_nvm.devs[d].valid = 0;
    }
    g_velux_nvm_next_slot = VELUX_NVM_SLOT_COUNT; // Force erase on first save
    velux_nvm_save();
  }
}

// =============================================================================
// 6. Device logic / CLI
// =============================================================================
// Device index: 0 = blind (KLI 312), 1..15 = skylight / skylight2..skylight15 (KLI 311)

static const char *dev_name(int dev)
{
  static const char *const k_names[VELUX_MAX_DEVICES] = {
    "blind",
    "skylight",
    "skylight2",
    "skylight3",
    "skylight4",
    "skylight5",
    "skylight6",
    "skylight7",
    "skylight8",
    "skylight9",
    "skylight10",
    "skylight11",
    "skylight12",
    "skylight13",
    "skylight14",
    "skylight15",
  };
  if (dev >= 0 && dev < (int)VELUX_MAX_DEVICES) {
    return k_names[dev];
  }
  return "skylight";
}

static bool parse_device(const char *s, int *dev)
{
  if (s == NULL || s[0] == '\0') {
    return false;
  }
  if (strcmp(s, "blind") == 0 || strcmp(s, "0") == 0) {
    *dev = 0;
    return true;
  }
  if (strcmp(s, "skylight") == 0 || strcmp(s, "sky") == 0
      || strcmp(s, "window") == 0 || strcmp(s, "1") == 0) {
    *dev = 1;
    return true;
  }
  const char *num = NULL;
  if (strncmp(s, "skylight", 8) == 0) {
    num = s + 8;
  } else if (strncmp(s, "window", 6) == 0) {
    num = s + 6;
  } else if (strncmp(s, "sky", 3) == 0) {
    num = s + 3;
  } else if (s[0] >= '0' && s[0] <= '9') {
    num = s;
  }
  if (num != NULL && num[0] >= '0' && num[0] <= '9') {
    char *end = NULL;
    long idx = strtol(num, &end, 10);
    if (end != NULL && *end == '\0' && idx >= 0 && idx < (long)VELUX_MAX_DEVICES) {
      *dev = (int)idx;
      return true;
    }
  }
  return false;
}

// Home Assistant position (0 = closed, 100 = open) <-> io-homecontrol main
// parameter (0x00 = open, 0xC8 = closed)
static inline uint8_t main0_to_ha_pct(uint8_t main0)
{
  return (uint8_t)(100U - ((uint32_t)main0 * 100U) / 200U);
}

static void velux_print_device_json(const char *event, int dev, const char *action)
{
  if (dev < 0 || dev >= (int)VELUX_MAX_DEVICES) {
    return;
  }
  const VeluxDevice_t *d = &g_velux_nvm.devs[dev];
  const uint8_t *addr = d->addr;
  const uint8_t *key  = d->key;
  uint16_t seq        = d->seq;
  uint8_t  pos        = d->pos;
  bool     paired     = (d->valid != 0);

  printf("{\"event\":\"%s\",\"device\":\"%s\",\"addr\":\"%02x%02x%02x\",\"action\":\"%s\","
         "\"position\":%u,\"seq\":%u,\"seq_hex\":\"0x%04X\",\"paired\":%s,"
         "\"transfer_key_set\":%s,\"key\":\"",
         event, dev_name(dev), addr[0], addr[1], addr[2], action,
         (unsigned int)pos, (unsigned int)seq, (unsigned int)seq,
         paired ? "true" : "false",
         g_velux_transfer_key_valid ? "true" : "false");
  for (int i = 0; i < 16; i++) {
    printf("%02x", key[i]);
  }
  printf("\"}\n");
}

static void velux_print_error(const char *msg)
{
  printf("{\"event\":\"velux_error\",\"error\":\"%s\"}\n", msg);
}

// Common 1-Way frame header: 01 69 6f <ctrl1> 20 00 <bcast 2B> <src 3B>
static void build_header(uint8_t *out, uint8_t ctrl1, uint8_t bcast_hi, uint8_t bcast_lo,
                         const uint8_t addr[3])
{
  out[0] = 0x01;
  out[1] = 0x69;
  out[2] = 0x6f;
  out[3] = ctrl1;
  out[4] = 0x20;
  out[5] = 0x00;
  out[6] = bcast_hi;
  out[7] = bcast_lo;
  memcpy(&out[8], addr, 3);
}

// Append appli payload, sequence, 6-byte MAC and CRC; returns total length
static uint16_t finish_frame(uint8_t *out, const uint8_t *appli, uint8_t appli_len,
                             uint16_t seq, const uint8_t key[16])
{
  uint16_t i = 11;
  memcpy(&out[i], appli, appli_len);
  i += appli_len;
  out[i++] = (uint8_t)(seq >> 8);
  out[i++] = (uint8_t)(seq & 0xFF);
  iohc_create_1w_hmac(&out[i], seq, key, appli, appli_len);
  i += 6;
  uint16_t crc = kermit_crc16(out, i);
  out[i++] = (uint8_t)(crc & 0xFF);
  out[i++] = (uint8_t)(crc >> 8);
  return i;
}

static void velux_stop_pair_capture(void);

// Generate a random 3-byte node address and 16-byte AES-128 key for virtual
// remote direct motor pairing (`pair_tx`), mixing RF entropy and chip state.
static void velux_generate_identity(int dev, uint8_t addr_out[3], uint8_t key_out[16])
{
  uint8_t raw[32] = {0};
  (void)RAIL_GetRadioEntropy(railHandle, raw, sizeof(raw));

  static uint32_t s_id_nonce = 0;
  s_id_nonce++;
  uint32_t mix[4] = {
    RAIL_GetTime(),
    g_velux_nvm.generation ^ ((uint32_t)dev << 24) ^ s_id_nonce,
  #ifndef VELUX_HOST_TEST
    DEVINFO->EUI64L,
    DEVINFO->EUI64H
  #else
    0x564C5832UL ^ s_id_nonce,
    0x104C2400UL ^ (uint32_t)dev
  #endif
  };
  uint8_t blk[16], addr_blk[16];
  memcpy(blk, mix, 16);
  for (int i = 0; i < 16; i++) {
    blk[i] ^= raw[16 + i];
  }
  aes128_ecb_encrypt(raw, blk, key_out);
  blk[0] ^= 0xA5U;
  aes128_ecb_encrypt(key_out, blk, addr_blk);
  memcpy(addr_out, addr_blk, 3);

  bool nz = false;
  for (int i = 0; i < 16; i++) {
    if (key_out[i] != 0) {
      nz = true;
    }
  }
  if (!nz) {
    key_out[0] = 0x01;
  }

  if ((addr_out[0] == 0 && addr_out[1] == 0 && addr_out[2] == 0)
      || (addr_out[0] == 0xFF && addr_out[1] == 0xFF && addr_out[2] == 0xFF)) {
    addr_out[2] ^= 0x01;
  }

  for (int i = 0; i < (int)VELUX_MAX_DEVICES; i++) {
    if (i != dev && g_velux_nvm.devs[i].valid
        && memcmp(addr_out, g_velux_nvm.devs[i].addr, 3) == 0) {
      addr_out[2] = (uint8_t)(addr_out[2] ^ 0x02U);
      if (addr_out[0] == 0 && addr_out[1] == 0 && addr_out[2] == 0) {
        addr_out[2] = 0x01;
      }
      i = -1; // re-check against all slots
    }
  }
}

// 34-byte 1-Way key-transfer (ADD, cmd 0x30) frame for direct motor pairing
static void velux_build_34b_pair_frame(int dev, const uint8_t addr[3], const uint8_t key[16],
                                       uint16_t seq, uint8_t out[34])
{
  // Broadcast class: blind 00 7f, skylight (window opener) 01 3f
  build_header(out, 0xfc, (dev == 0) ? 0x00 : 0x01, (dev == 0) ? 0x7f : 0x3f, addr);
  out[11] = 0x30;
  iohc_crypt_1w_key(addr, key, &out[12]);
  out[28] = 0x01;   // Manufacturer ID: 0x01 (VELUX)
  out[29] = 0x01;
  out[30] = (uint8_t)(seq >> 8);
  out[31] = (uint8_t)(seq & 0xFF);
  uint16_t crc = kermit_crc16(out, 32);
  out[32] = (uint8_t)(crc & 0xFF);
  out[33] = (uint8_t)(crc >> 8);
}

// Stage 1: 30-byte non-LPM pre-command (byte 17 is always 0xC8)
static void velux_build_30b_frame(int dev, const uint8_t addr[3], const uint8_t key[16],
                                  uint16_t seq, uint8_t out[30])
{
  static const uint8_t appli[9] = { 0x00, 0x01, 0x61, 0xd4, 0x00, 0x80, 0xc8, 0x00, 0x00 };
  // Broadcast class: blind 00 7f, skylight (window opener) 01 3f
  build_header(out, 0xf8, (dev == 0) ? 0x00 : 0x01, (dev == 0) ? 0x7f : 0x3f, addr);
  finish_frame(out, appli, sizeof(appli), seq, key);
}

// Stage 2: 28-byte LPM command carrying the target position / action
static void velux_build_28b_frame(const uint8_t addr[3], const uint8_t key[16],
                                  uint16_t seq, uint8_t main0, uint8_t out[28])
{
  const uint8_t appli[7] = { 0x00, 0x01, 0x61, main0, 0x00, 0x00, 0x00 };
  build_header(out, 0xf6, 0x00, 0x3f, addr);
  finish_frame(out, appli, sizeof(appli), seq, key);
}

// Send open (0x00) / close (0xC8) / stop (0xD2) / position (0x01..0xC7).
// One button press = Stage 1 (seq N) + Stage 2 (seq N+1); every channel
// repetition reuses the same pair, otherwise a moving motor will STOP.
static void velux_exec_command(int dev, uint8_t main0, const char *action_name)
{
  VeluxDevice_t *d = &g_velux_nvm.devs[dev];
  if (!d->valid) {
    printf("{\"event\":\"velux_error\",\"device\":\"%s\",\"error\":\"Device not paired yet. "
           "Run 'velux pair %s' (clone remote) or 'velux pair_tx %s' (pair directly to motor).\"}\n",
           dev_name(dev), dev_name(dev), dev_name(dev));
    return;
  }

  const uint8_t *addr = d->addr;
  const uint8_t *key  = d->key;
  uint16_t *seq_p     = &d->seq;
  uint8_t  *pos_p     = &d->pos;
  uint16_t seq_n      = *seq_p;

  // Persist new counter + position before transmitting
  if (main0 <= 0xC8) {
    *pos_p = main0_to_ha_pct(main0);
  }
  *seq_p = (uint16_t)(seq_n + 2U);
  velux_nvm_save();

  uint8_t f30[30], f28[28];
  velux_build_30b_frame(dev, addr, key, seq_n, f30);
  velux_build_28b_frame(addr, key, (uint16_t)(seq_n + 1U), main0, f28);

  velux_transmit(f30, sizeof(f30), false, VELUX_DEFAULT_BURSTS);
  velux_transmit(f28, sizeof(f28), true, VELUX_DEFAULT_BURSTS);

  velux_print_device_json("velux_state", dev, action_name);
}

// Transmit a 34-byte 1-Way key-transfer (0x30) burst directly to a motor in pairing mode
static void velux_exec_pair_tx(int dev, bool force_new)
{
  if (!g_velux_transfer_key_valid) {
    velux_print_error("1-Way transfer key not set. Run 'velux set_transfer_key <32-hex>' first.");
    return;
  }
  if (g_velux_pair_mode) {
    velux_stop_pair_capture();
  }

  VeluxDevice_t *d  = &g_velux_nvm.devs[dev];
  uint8_t  *addr_p  = d->addr;
  uint8_t  *key_p   = d->key;
  uint16_t *seq_p   = &d->seq;
  uint8_t  *pos_p   = &d->pos;
  uint16_t *valid_p = &d->valid;

  if (force_new || (*valid_p == 0)) {
    velux_generate_identity(dev, addr_p, key_p);
    *seq_p = 1;
    *pos_p = 0;
    *valid_p = 1;
  }

  uint16_t seq_n = *seq_p;
  *seq_p = (uint16_t)(seq_n + 1U);
  velux_nvm_save();

  uint8_t f34[34];
  velux_build_34b_pair_frame(dev, addr_p, key_p, seq_n, f34);

  velux_transmit(f34, sizeof(f34), false, VELUX_DEFAULT_BURSTS);
  velux_transmit(f34, sizeof(f34), true, VELUX_DEFAULT_BURSTS);

  velux_print_device_json("velux_paired", dev, "pair_tx");
}

static void velux_handle_pair_tx_arg(int dev, const char *opt)
{
  bool force_new = (opt != NULL && strcmp(opt, "new") == 0);
  if (opt != NULL && !force_new) {
    velux_print_error("Usage: velux pair_tx <blind|skylight> [new]");
    return;
  }
  velux_exec_pair_tx(dev, force_new);
}

static void velux_start_pair_capture(int dev)
{
  if (!g_velux_transfer_key_valid) {
    velux_print_error("1-Way transfer key not set. Run 'velux set_transfer_key <32-hex>' first (or use 'velux setkey').");
    return;
  }

  g_velux_pair_mode = true;
  g_velux_pair_target = dev;
  velux_start_fifo_rx();

  printf("{\"event\":\"velux_pairing_armed\",\"device\":\"%s\","
         "\"info\":\"Press the rear PAIR/RESET button on the remote now...\"}\n", dev_name(dev));
}

static void velux_stop_pair_capture(void)
{
  g_velux_pair_mode = false;
  velux_start_fifo_rx();
}

// Handle a decoded, CRC-valid frame
// Exact iown-home 2-Way IV + HMAC (AES-128-ECB with system_key, truncated to 6B)
static void iohc_create_2w_hmac(uint8_t hmac_out[6], const uint8_t challenge[6],
                                const uint8_t key[16], const uint8_t *frame_data,
                                uint8_t data_len)
{
  uint8_t iv[16];
  uint8_t c1 = 0, c2 = 0;
  for (uint8_t i = 0; i < data_len; i++) {
    iohc_checksum_step(frame_data[i], &c1, &c2);
    if (i < 8) {
      iv[i] = frame_data[i];
    }
  }
  for (uint8_t i = data_len; i < 8; i++) {
    iv[i] = 0x55;
  }
  iv[8] = c1;
  iv[9] = c2;
  memcpy(&iv[10], challenge, 6);

  uint8_t enc[16];
  aes128_ecb_encrypt(key, iv, enc);
  memcpy(hmac_out, enc, 6);
}

// Exact iown-home 2-Way key wrap/unwrap (XOR with AES-128-ECB(TRANSFER_KEY, [0x55*10 | challenge]))
static void iohc_crypt_2w_key(const uint8_t challenge[6], const uint8_t in[16], uint8_t out[16])
{
  uint8_t iv[16];
  memset(iv, 0x55, 10);
  memcpy(&iv[10], challenge, 6);
  uint8_t mask[16];
  aes128_ecb_encrypt(g_velux_transfer_key, iv, mask);
  for (int i = 0; i < 16; i++) {
    out[i] = (uint8_t)(in[i] ^ mask[i]);
  }
}

static void velux_on_rx_valid_frame(const uint8_t *psdu, uint16_t len)
{
  if (len < 12 || psdu[0] != 0x01 || psdu[1] != 0x69 || psdu[2] != 0x6f) {
    return;
  }
  velux_led_pulse(60);
  g_rx_crc_ok_count++;
  const uint8_t *src = &psdu[8];

  // Auto-handle KLR 100 impersonation during 2w_copy: 0x29 -> send 0x2C + 0x46 -> listen ch 5
  if (g_velux_2w_copy_mode && len >= 14 && psdu[11] == 0x29
      && memcmp(&psdu[5], g_velux_2w_src, 3) == 0) {
    uint8_t klr[3] = { psdu[8], psdu[9], psdu[10] };
    printf("{\"event\":\"velux_2w_copy_found_pad\",\"pad\":\"%02x%02x%02x\"}\n",
           klr[0], klr[1], klr[2]);
    // 1. Send exact verified 0x2C Confirm (14B, ctrl2=0x30)
    uint8_t f2c[14];
    f2c[0] = 0x01; f2c[1] = 0x69; f2c[2] = 0x6f; f2c[3] = 0x48; f2c[4] = 0x30;
    memcpy(&f2c[5], klr, 3);
    memcpy(&f2c[8], g_velux_2w_src, 3);
    f2c[11] = 0x2c;
    uint16_t crc = kermit_crc16(f2c, 12);
    f2c[12] = (uint8_t)(crc & 0xFF);
    f2c[13] = (uint8_t)(crc >> 8);
    velux_transmit(f2c, sizeof(f2c), false, 2);

    // 1b. Send exact verified 0x2E 02 (15B, ctrl1=0x49, ctrl2=0x30)
    uint8_t f2e[15];
    f2e[0] = 0x01; f2e[1] = 0x69; f2e[2] = 0x6f; f2e[3] = 0x49; f2e[4] = 0x30;
    memcpy(&f2e[5], klr, 3);
    memcpy(&f2e[8], g_velux_2w_src, 3);
    f2e[11] = 0x2e;
    f2e[12] = 0x02;
    crc = kermit_crc16(f2e, 13);
    f2e[13] = (uint8_t)(crc & 0xFF);
    f2e[14] = (uint8_t)(crc >> 8);
    velux_transmit(f2e, sizeof(f2e), false, 2);

    // 2. Send exact verified 0x46 Config Request (23B)
    uint8_t f46[23];
    f46[0] = 0x01; f46[1] = 0x69; f46[2] = 0x6f; f46[3] = 0x51; f46[4] = 0x00;
    memcpy(&f46[5], klr, 3);
    memcpy(&f46[8], g_velux_2w_src, 3);
    f46[11] = 0x46;
    f46[12] = 0x01; f46[13] = 0x00; f46[14] = 0x00; f46[15] = 0x00;
    f46[16] = 0x03; f46[17] = 0x00; f46[18] = 0x00; f46[19] = 0x00;
    f46[20] = 0x00;
    crc = kermit_crc16(f46, 21);
    f46[21] = (uint8_t)(crc & 0xFF);
    f46[22] = (uint8_t)(crc >> 8);
    velux_transmit(f46, sizeof(f46), false, 2);

    // 3. Lock RX on ch 5 (2450 MHz) to catch 0x47 / 0x31 / 0x32
    g_velux_scan_mode = false;
    g_velux_rx_channel = 5;
    velux_start_fifo_rx();
    printf("{\"event\":\"velux_2w_copy_sent_46\",\"dst\":\"%02x%02x%02x\",\"channel\":5}\n",
           klr[0], klr[1], klr[2]);
    return;
  }

  if (g_velux_2w_copy_mode && len >= 14 && psdu[11] == 0x47
      && memcmp(&psdu[5], g_velux_2w_src, 3) == 0) {
    printf("{\"event\":\"velux_2w_copy_cfg_ack\",\"pad\":\"%02x%02x%02x\"}\n",
           psdu[8], psdu[9], psdu[10]);
  }

  // Auto-handle 2-Way key-transfer frames (cmd 0x31 / 0x32)
  if (len >= 12 && (psdu[11] == 0x31 || psdu[11] == 0x32)) {
    // Case A: short 0x31 ASK_CHALLENGE from KLR 200 during Copy Control Pad
    if (g_velux_2w_copy_mode && psdu[11] == 0x31 && len < 28) {
      uint32_t r0 = RAIL_GetTime() ^ (uint32_t)(g_rx_crc_ok_count * 2654435761UL);
      g_velux_2w_copy_chal[0] = (uint8_t)(r0);
      g_velux_2w_copy_chal[1] = (uint8_t)(r0 >> 8);
      g_velux_2w_copy_chal[2] = (uint8_t)(r0 >> 16);
      g_velux_2w_copy_chal[3] = (uint8_t)(r0 >> 24);
      g_velux_2w_copy_chal[4] = (uint8_t)(psdu[8] ^ 0xA5);
      g_velux_2w_copy_chal[5] = (uint8_t)(psdu[10] ^ 0x5A);
      g_velux_2w_copy_chal_valid = true;

      uint8_t chal_pkt[20];
      chal_pkt[0] = 0x01; chal_pkt[1] = 0x69; chal_pkt[2] = 0x6f; chal_pkt[3] = 0x0e; chal_pkt[4] = 0x00;
      memcpy(&chal_pkt[5], &psdu[8], 3);       // dst = sender (KLR 200)
      memcpy(&chal_pkt[8], g_velux_2w_src, 3); // src = our virtual pad
      chal_pkt[11] = 0x3c;
      memcpy(&chal_pkt[12], g_velux_2w_copy_chal, 6);
      uint16_t crc = kermit_crc16(chal_pkt, 18);
      chal_pkt[18] = (uint8_t)(crc & 0xFF);
      chal_pkt[19] = (uint8_t)(crc >> 8);
      velux_transmit(chal_pkt, sizeof(chal_pkt), false, 1);
      printf("{\"event\":\"velux_2w_copy_chal_sent\",\"dst\":\"%02x%02x%02x\","
             "\"challenge\":\"%02x%02x%02x%02x%02x%02x\"}\n",
             psdu[8], psdu[9], psdu[10],
             g_velux_2w_copy_chal[0], g_velux_2w_copy_chal[1], g_velux_2w_copy_chal[2],
             g_velux_2w_copy_chal[3], g_velux_2w_copy_chal[4], g_velux_2w_copy_chal[5]);
      return;
    }

    // Case B: full 0x31 / 0x32 key transfer carrying 16-byte encrypted System Key
    if (len >= 30) {
      printf("{\"event\":\"velux_2w_key_frame\",\"cmd\":\"0x%02x\",\"len\":%u,\"hex\":\"",
             (unsigned int)psdu[11], (unsigned int)len);
      for (uint16_t i = 0; i < len; i++) {
        printf("%02x", psdu[i]);
      }
      printf("\"}\n");

      if (g_velux_transfer_key_valid && g_velux_2w_copy_chal_valid) {
        uint8_t plain_k[16];
        iohc_crypt_2w_key(g_velux_2w_copy_chal, &psdu[12], plain_k);
        memcpy(g_velux_2w_key, plain_k, 16);
        g_velux_2w_key_valid = true;
        g_velux_2w_copy_mode = false;
        printf("{\"event\":\"velux_2w_key_captured\",\"key_2w_set\":true,"
               "\"src\":\"%02x%02x%02x\",\"key\":\"",
               psdu[8], psdu[9], psdu[10]);
        for (int i = 0; i < 16; i++) {
          printf("%02x", plain_k[i]);
        }
        printf("\"}\n");
      }
    }
  }

  // Log 2-Way challenge (cmd 0x3C) and auto-reply with 0x3D if 2W key is loaded
  // Verified on-air byte order: [5..7]=dst, [8..10]=src
  if (len == 20 && (psdu[3] & 0x3f) == 0x0e && psdu[11] == 0x3c) {
    printf("{\"event\":\"velux_2w_challenge\",\"dst\":\"%02x%02x%02x\",\"src\":\"%02x%02x%02x\","
           "\"challenge\":\"%02x%02x%02x%02x%02x%02x\"}\n",
           psdu[5], psdu[6], psdu[7], psdu[8], psdu[9], psdu[10],
           psdu[12], psdu[13], psdu[14], psdu[15], psdu[16], psdu[17]);
    if (g_velux_2w_key_valid && memcmp(&psdu[5], g_velux_2w_src, 3) == 0) {
      uint8_t resp[20];
      uint8_t mac[6];
      const uint8_t challenge_frame[7] = {
        0x3d, psdu[12], psdu[13], psdu[14], psdu[15], psdu[16], psdu[17]
      };
      iohc_create_2w_hmac(mac, &psdu[12], g_velux_2w_key, challenge_frame, sizeof(challenge_frame));
      resp[0] = 0x01; resp[1] = 0x69; resp[2] = 0x6f; resp[3] = 0x0e; resp[4] = 0x00;
      memcpy(&resp[5], &psdu[8], 3);       // dst = original sender
      memcpy(&resp[8], g_velux_2w_src, 3); // src = our controller
      resp[11] = 0x3d;
      memcpy(&resp[12], mac, 6);
      uint16_t crc = kermit_crc16(resp, 18);
      resp[18] = (uint8_t)(crc & 0xFF);
      resp[19] = (uint8_t)(crc >> 8);
      velux_transmit(resp, sizeof(resp), false, 1);
    }
    return;
  }

  // 0. Passive 2-Way status reply (20 bytes, ctrl1 0x8e, cmd 0x04)
  // Frame: 01 69 6f 8e 00 <src 3B> <dst 3B> 04 <status> <hi> <main0> <param> ...
  if (len == 20 && psdu[3] == 0x8e && psdu[11] == 0x04) {
    const uint8_t *s = &psdu[5];
    const uint8_t *d = &psdu[8];
    uint8_t status = psdu[12];
    uint8_t main0  = psdu[14];
    uint8_t pos    = (main0 <= 0xC8) ? main0_to_ha_pct(main0) : 0;
    bool moving    = (psdu[15] != 0);
    printf("{\"event\":\"velux_2w_status\",\"src\":\"%02x%02x%02x\","
           "\"dst\":\"%02x%02x%02x\",\"status\":%u,\"main0\":%u,"
           "\"position\":%u,\"moving\":%s}\n",
           s[0], s[1], s[2], d[0], d[1], d[2],
           (unsigned int)status, (unsigned int)main0,
           (unsigned int)pos, moving ? "true" : "false");
    return;
  }

  // 0b. Passive 2-Way ACTIVATE command (20 bytes, ctrl1 0x4e/0x0e, cmd 0x00, appli 0x01)
  if (len == 20 && (psdu[3] & 0x3f) == 0x0e && psdu[11] == 0x00 && psdu[12] == 0x01) {
    uint8_t main0 = psdu[14];
    uint8_t pos   = (main0 <= 0xC8) ? main0_to_ha_pct(main0) : 0;
    printf("{\"event\":\"velux_2w_cmd_seen\",\"dst\":\"%02x%02x%02x\","
           "\"src\":\"%02x%02x%02x\",\"main0\":%u,\"position\":%u}\n",
           psdu[5], psdu[6], psdu[7], psdu[8], psdu[9], psdu[10],
           (unsigned int)main0, (unsigned int)pos);
    return;
  }

  // 0c. Passive 1-Way command (LPM 28B 0xf6 or non-LPM 30B 0xf8):
  //     report position & rolling sequence code so HA stays in sync.
  if (len == 28 && (psdu[3] & 0x3f) == 0x36
      && psdu[11] == 0x00 && psdu[12] == 0x01 && psdu[13] == 0x61) {
    uint8_t main0 = psdu[14];
    uint16_t rx_seq = (uint16_t)(((uint16_t)psdu[18] << 8) | psdu[19]);
    uint8_t pos = (main0 <= 0xC8) ? main0_to_ha_pct(main0) : 0;
    printf("{\"event\":\"velux_1w_rx\",\"addr\":\"%02x%02x%02x\","
           "\"main0\":%u,\"position\":%u,\"seq\":%u}\n",
           src[0], src[1], src[2], (unsigned int)main0,
           (unsigned int)pos, (unsigned int)rx_seq);
  } else if (len == 30 && (psdu[3] & 0x3f) == 0x38
             && psdu[11] == 0x00 && psdu[12] == 0x01 && psdu[13] == 0x61) {
    uint8_t main0 = psdu[17];
    uint16_t rx_seq = (uint16_t)(((uint16_t)psdu[20] << 8) | psdu[21]);
    uint8_t pos = (main0 <= 0xC8) ? main0_to_ha_pct(main0) : 0;
    printf("{\"event\":\"velux_1w_rx\",\"addr\":\"%02x%02x%02x\","
           "\"main0\":%u,\"position\":%u,\"seq\":%u}\n",
           src[0], src[1], src[2], (unsigned int)main0,
           (unsigned int)pos, (unsigned int)rx_seq);
  }

  // 1. Key-transfer frame (34 bytes, cmd 0x30) from the rear PAIR button
  if (len == 34 && psdu[11] == 0x30) {
    if (!g_velux_transfer_key_valid) {
      velux_print_error("Captured key-transfer frame, but the 1-Way transfer key is not set. Run 'velux set_transfer_key <32-hex>' first.");
      return;
    }
    uint8_t master_key[16];
    iohc_crypt_1w_key(src, &psdu[12], master_key);
    uint16_t rx_seq = (uint16_t)(((uint16_t)psdu[30] << 8) | psdu[31]);
    uint16_t next_seq = (uint16_t)(rx_seq + 1U);

    if (g_velux_pair_mode) {
      int dev = g_velux_pair_target;
      memcpy(g_velux_nvm.devs[dev].addr, src, 3);
      memcpy(g_velux_nvm.devs[dev].key, master_key, 16);
      g_velux_nvm.devs[dev].seq = next_seq;
      g_velux_nvm.devs[dev].valid = 1;
      velux_nvm_save();
      velux_stop_pair_capture();
      velux_print_device_json("velux_paired", dev, "paired");
      return;
    }

    // Not actively pairing: only refresh keys/counters for an already-paired
    // address when the key changed or the rolling counter advanced.
    int dev = -1;
    for (int i = 0; i < (int)VELUX_MAX_DEVICES; i++) {
      if (g_velux_nvm.devs[i].valid && memcmp(src, g_velux_nvm.devs[i].addr, 3) == 0) {
        bool key_changed = (memcmp(g_velux_nvm.devs[i].key, master_key, 16) != 0);
        int16_t delta = (int16_t)(next_seq - g_velux_nvm.devs[i].seq);
        if (key_changed || delta > 0) {
          memcpy(g_velux_nvm.devs[i].key, master_key, 16);
          g_velux_nvm.devs[i].seq = next_seq;
          dev = i;
        }
        break;
      }
    }
    if (dev >= 0) {
      velux_nvm_save();
      velux_print_device_json("velux_paired", dev, "paired");
    }
    return;
  }

  // 2. Command from a paired wall switch: follow its rolling counter/position
  int dev = -1;
  for (int i = 0; i < (int)VELUX_MAX_DEVICES; i++) {
    if (g_velux_nvm.devs[i].valid && memcmp(src, g_velux_nvm.devs[i].addr, 3) == 0) {
      dev = i;
      break;
    }
  }
  if (dev < 0 || (len != 28 && len != 30)) {
    return;
  }

  uint8_t appli_len = (uint8_t)(len - 21U);
  uint16_t rx_seq = (uint16_t)(((uint16_t)psdu[len - 10U] << 8) | psdu[len - 9U]);
  uint16_t next_seq = (uint16_t)(rx_seq + 1U);
  const uint8_t *dev_key = g_velux_nvm.devs[dev].key;
  uint16_t *seq_p = &g_velux_nvm.devs[dev].seq;
  uint8_t *pos_p  = &g_velux_nvm.devs[dev].pos;

  // Authenticate the 6-byte 1-Way MAC so random CRC collisions cannot corrupt seq
  uint8_t expected_mac[6];
  iohc_create_1w_hmac(expected_mac, rx_seq, dev_key, &psdu[11], appli_len);
  if (memcmp(expected_mac, &psdu[len - 8U], 6) != 0) {
    return;
  }

  const char *act = "sync";
  bool have_pos = false;
  uint8_t ha_pos = 0;
  if (len == 28 && psdu[13] == 0x61) {
    uint8_t main0 = psdu[14];
    act = (main0 == 0x00) ? "open" : (main0 == 0xC8) ? "close" : (main0 == 0xD2) ? "stop" : "pos";
    if (main0 <= 0xC8) {
      have_pos = true;
      ha_pos = main0_to_ha_pct(main0);
    }
  }

  // Monotonic modular 16-bit counter guard: never regress seq backwards
  // (e.g. from Pass 2 rescanning Stage 1 after Stage 2, or from a stale remote)
  // and skip duplicate W0..W3 windows to avoid redundant Flash writes.
  int16_t delta = (int16_t)(next_seq - *seq_p);
  bool changed = false;
  if (delta > 0) {
    *seq_p = next_seq;
    changed = true;
    if (have_pos) {
      *pos_p = ha_pos;
    }
  } else if (delta == 0 && have_pos && *pos_p != ha_pos) {
    *pos_p = ha_pos;
    changed = true;
  }
  if (changed) {
    velux_nvm_save();
    velux_print_device_json("velux_remote", dev, act);
  }
}

static int parse_hex_bytes(const char *hex_str, uint8_t *out, int max_bytes)
{
  int count = 0;
  while (*hex_str && count < max_bytes) {
    while (*hex_str == ' ' || *hex_str == ':') {
      hex_str++;
    }
    if (!hex_str[0] || !hex_str[1]) {
      break;
    }
    char buf[3] = { hex_str[0], hex_str[1], 0 };
    out[count++] = (uint8_t)strtoul(buf, NULL, 16);
    hex_str += 2;
  }
  return count;
}

static void cli_print_status_all(void)
{
  velux_print_device_json("velux_status", 0, "status");
  velux_print_device_json("velux_status", 1, "status");
  for (int i = 2; i < (int)VELUX_MAX_DEVICES; i++) {
    if (g_velux_nvm.devs[i].valid) {
      velux_print_device_json("velux_status", i, "status");
    }
  }
}

/*
 * velux [status]
 * velux set_transfer_key <32-hex>
 * velux pair <blind|skylight>      velux stop_pair
 * velux pair_tx <blind|skylight> [new]
 * velux <blind|skylight> <open|close|stop|vent|pos N|status|pair|pair_tx>
 * velux setkey <blind|skylight> <32-hex-key> [6-hex-addr]
 * velux setseq <blind|skylight> <seq>
 * velux reset_nvm
 */
void cli_velux(sl_cli_command_arg_t *args)
{
  int argc = sl_cli_get_argument_count(args);
  const char *a0 = (argc > 0) ? sl_cli_get_argument_string(args, 0) : "status";
  const char *a1 = (argc > 1) ? sl_cli_get_argument_string(args, 1) : NULL;
  const char *a2 = (argc > 2) ? sl_cli_get_argument_string(args, 2) : NULL;
  const char *a3 = (argc > 3) ? sl_cli_get_argument_string(args, 3) : NULL;
  int dev = 1;

  if (strcmp(a0, "status") == 0 || strcmp(a0, "info") == 0) {
    cli_print_status_all();
    return;
  }

  if (strcmp(a0, "sensors") == 0) {
    velux_print_sensors_json();
    return;
  }

  // Stateless unlimited-device TX:
  // velux tx_raw <blind|skylight> <6-hex-addr> <32-hex-key> <seq> <main0>
  if (strcmp(a0, "tx_raw") == 0) {
    int type_dev = 1;
    uint8_t addr[3], key[16];
    const char *a4 = (argc > 4) ? sl_cli_get_argument_string(args, 4) : NULL;
    const char *a5 = (argc > 5) ? sl_cli_get_argument_string(args, 5) : NULL;
    if (!parse_device(a1, &type_dev) || a2 == NULL || a3 == NULL || a4 == NULL || a5 == NULL
        || parse_hex_bytes(a2, addr, 3) != 3 || parse_hex_bytes(a3, key, 16) != 16) {
      velux_print_error("Usage: velux tx_raw <blind|skylight> <6-hex-addr> <32-hex-key> <seq> <main0>");
      return;
    }
    int is_blind = (type_dev == 0) ? 0 : 1;
    uint16_t seq_n = (uint16_t)strtoul(a4, NULL, 0);
    uint8_t main0 = (uint8_t)strtoul(a5, NULL, 0);
    uint8_t f30[30], f28[28];
    velux_build_30b_frame(is_blind, addr, key, seq_n, f30);
    velux_build_28b_frame(addr, key, (uint16_t)(seq_n + 1U), main0, f28);
    velux_transmit(f30, sizeof(f30), false, VELUX_DEFAULT_BURSTS);
    velux_transmit(f28, sizeof(f28), true, VELUX_DEFAULT_BURSTS);
    uint8_t pos = (main0 <= 0xC8) ? main0_to_ha_pct(main0) : 0;
    printf("{\"event\":\"velux_tx_raw\",\"addr\":\"%02x%02x%02x\",\"seq\":%u,\"position\":%u}\n",
           addr[0], addr[1], addr[2], (unsigned int)(seq_n + 2U), (unsigned int)pos);
    return;
  }

  // Stateless unlimited-device pairing broadcast:
  // velux pair_tx_raw <blind|skylight> <6-hex-addr> <32-hex-key> <seq>
  if (strcmp(a0, "pair_tx_raw") == 0) {
    int type_dev = 1;
    uint8_t addr[3], key[16];
    const char *a4 = (argc > 4) ? sl_cli_get_argument_string(args, 4) : NULL;
    if (!g_velux_transfer_key_valid) {
      velux_print_error("1-Way transfer key not set.");
      return;
    }
    if (!parse_device(a1, &type_dev) || a2 == NULL || a3 == NULL || a4 == NULL
        || parse_hex_bytes(a2, addr, 3) != 3 || parse_hex_bytes(a3, key, 16) != 16) {
      velux_print_error("Usage: velux pair_tx_raw <blind|skylight> <6-hex-addr> <32-hex-key> <seq>");
      return;
    }
    int is_blind = (type_dev == 0) ? 0 : 1;
    uint16_t seq_n = (uint16_t)strtoul(a4, NULL, 0);
    uint8_t f34[34];
    velux_build_34b_pair_frame(is_blind, addr, key, seq_n, f34);
    velux_transmit(f34, sizeof(f34), false, VELUX_DEFAULT_BURSTS);
    velux_transmit(f34, sizeof(f34), true, VELUX_DEFAULT_BURSTS);
    printf("{\"event\":\"velux_pair_tx_raw\",\"addr\":\"%02x%02x%02x\",\"seq\":%u}\n",
           addr[0], addr[1], addr[2], (unsigned int)(seq_n + 1U));
    return;
  }

  if (strcmp(a0, "set_2w_key") == 0) {
    uint8_t k[16];
    if (a1 == NULL || parse_hex_bytes(a1, k, 16) != 16) {
      velux_print_error("Usage: velux set_2w_key <32-hex> [6-hex-src-addr]");
      return;
    }
    memcpy(g_velux_2w_key, k, 16);
    g_velux_2w_key_valid = true;
    if (a2 != NULL) {
      parse_hex_bytes(a2, g_velux_2w_src, 3);
    }
    printf("{\"event\":\"velux_2w_key\",\"key_2w_set\":true,\"src\":\"%02x%02x%02x\"}\n",
           g_velux_2w_src[0], g_velux_2w_src[1], g_velux_2w_src[2]);
    return;
  }

  if (strcmp(a0, "2w_poll") == 0) {
    uint8_t dst[3];
    uint8_t src[3];
    if (a1 == NULL || parse_hex_bytes(a1, dst, 3) != 3) {
      velux_print_error("Usage: velux 2w_poll <6-hex-dst-addr> [6-hex-src-addr]");
      return;
    }
    if (a2 != NULL && parse_hex_bytes(a2, src, 3) == 3) {
      memcpy(src, src, 3);
    } else {
      memcpy(src, g_velux_2w_src, 3);
    }
    uint8_t f17[17];
    f17[0] = 0x01; f17[1] = 0x69; f17[2] = 0x6f; f17[3] = 0x4b; f17[4] = 0x00;
    memcpy(&f17[5], dst, 3);             // dst = target node
    memcpy(&f17[8], src, 3);             // src = controller node
    f17[11] = 0x03; f17[12] = 0x02; f17[13] = 0x00; f17[14] = 0x00;
    uint16_t crc = kermit_crc16(f17, 15);
    f17[15] = (uint8_t)(crc & 0xFF);
    f17[16] = (uint8_t)(crc >> 8);
    g_velux_rx_channel = 5;
    velux_transmit(f17, sizeof(f17), false, 2);
    printf("{\"event\":\"velux_2w_poll\",\"dst\":\"%02x%02x%02x\",\"src\":\"%02x%02x%02x\"}\n",
           dst[0], dst[1], dst[2], src[0], src[1], src[2]);
    return;
  }

  if (strcmp(a0, "2w_cmd") == 0) {
    uint8_t dst[3];
    if (a1 == NULL || a2 == NULL || parse_hex_bytes(a1, dst, 3) != 3) {
      velux_print_error("Usage: velux 2w_cmd <6-hex-dst-addr> <main0>");
      return;
    }
    uint8_t main0 = (uint8_t)strtoul(a2, NULL, 0);
    uint8_t f20[20];
    f20[0] = 0x01; f20[1] = 0x69; f20[2] = 0x6f; f20[3] = 0x4e; f20[4] = 0x00;
    memcpy(&f20[5], dst, 3);             // dst = target node
    memcpy(&f20[8], g_velux_2w_src, 3);  // src = our controller
    f20[11] = 0x00; f20[12] = 0x01; f20[13] = 0x63; f20[14] = main0;
    f20[15] = 0x00; f20[16] = 0x00; f20[17] = 0x00;
    uint16_t crc = kermit_crc16(f20, 18);
    f20[18] = (uint8_t)(crc & 0xFF);
    f20[19] = (uint8_t)(crc >> 8);
    velux_transmit(f20, sizeof(f20), false, VELUX_DEFAULT_BURSTS);
    printf("{\"event\":\"velux_2w_cmd\",\"dst\":\"%02x%02x%02x\",\"main0\":%u}\n",
           dst[0], dst[1], dst[2], (unsigned int)main0);
    return;
  }

  if (strcmp(a0, "2w_copy") == 0) {
    if (a1 != NULL) {
      parse_hex_bytes(a1, g_velux_2w_src, 3);
    }
    g_velux_scan_mode = false;
    g_velux_sniff_mode = true;
    g_velux_2w_copy_mode = true;
    g_velux_2w_copy_chal_valid = false;
    g_velux_rx_channel = 0;

    // Exact live-verified 2.4 GHz KLR 100 DISCOVER frames (14B, dst=00 ff fb & 00 00 3b)
    uint8_t f28[14];
    f28[0] = 0x01; f28[1] = 0x69; f28[2] = 0x6f; f28[3] = 0xc8; f28[4] = 0x10;
    f28[5] = 0x00; f28[6] = 0xff; f28[7] = 0xfb;
    memcpy(&f28[8], g_velux_2w_src, 3);
    f28[11] = 0x28;
    uint16_t crc = kermit_crc16(f28, 12);
    f28[12] = (uint8_t)(crc & 0xFF);
    f28[13] = (uint8_t)(crc >> 8);
    velux_transmit(f28, sizeof(f28), false, 3);

    f28[5] = 0x00; f28[6] = 0x00; f28[7] = 0x3b;
    crc = kermit_crc16(f28, 12);
    f28[12] = (uint8_t)(crc & 0xFF);
    f28[13] = (uint8_t)(crc >> 8);
    velux_transmit(f28, sizeof(f28), false, 3);
    velux_start_fifo_rx();
    printf("{\"event\":\"velux_2w_copy_started\",\"src\":\"%02x%02x%02x\",\"channel\":0}\n",
           g_velux_2w_src[0], g_velux_2w_src[1], g_velux_2w_src[2]);
    return;
  }

  if (strcmp(a0, "2w_pair") == 0) {
    g_velux_rx_channel = 5;
    g_velux_sniff_mode = true;
    g_velux_2w_copy_mode = true;
    g_velux_2w_copy_chal_valid = false;
    velux_start_fifo_rx();
    printf("{\"event\":\"velux_2w_pair_armed\",\"channel\":5,\"copy_mode\":true,"
           "\"info\":\"Ready to receive 2-Way copy (0x31->0x3C->0x32) on ch 5 (2450 MHz)...\"}\n");
    return;
  }

  // Send 2-Way ASK_CHALLENGE (cmd 0x31, unauthenticated) to a target 2W node
  // and immediately listen on ch 5 (2450 MHz) for its 0x3C 6-byte challenge.
  if (strcmp(a0, "2w_decrypt_key") == 0) {
    uint8_t enc_k[16], chal[6], plain_k[16];
    if (!g_velux_transfer_key_valid) {
      velux_print_error("1-Way transfer key not set.");
      return;
    }
    if (a1 == NULL || a2 == NULL
        || parse_hex_bytes(a1, enc_k, 16) != 16
        || parse_hex_bytes(a2, chal, 6) != 6) {
      velux_print_error("Usage: velux 2w_decrypt_key <32-hex-enc-key> <12-hex-challenge>");
      return;
    }
    iohc_crypt_2w_key(chal, enc_k, plain_k);
    memcpy(g_velux_2w_key, plain_k, 16);
    g_velux_2w_key_valid = true;
    printf("{\"event\":\"velux_2w_key\",\"key_2w_set\":true,\"key\":\"");
    for (int i = 0; i < 16; i++) {
      printf("%02x", plain_k[i]);
    }
    printf("\"}\n");
    return;
  }

  if (strcmp(a0, "2w_ask_challenge") == 0) {
    uint8_t dst[3];
    if (a1 == NULL || parse_hex_bytes(a1, dst, 3) != 3) {
      velux_print_error("Usage: velux 2w_ask_challenge <6-hex-dst-addr>");
      return;
    }
    uint8_t f14[14];
    f14[0] = 0x01; f14[1] = 0x69; f14[2] = 0x6f; f14[3] = 0x08; f14[4] = 0x00;
    memcpy(&f14[5], dst, 3);             // dst = target node
    memcpy(&f14[8], g_velux_2w_src, 3);  // src = our controller
    f14[11] = 0x31;
    uint16_t crc = kermit_crc16(f14, 12);
    f14[12] = (uint8_t)(crc & 0xFF);
    f14[13] = (uint8_t)(crc >> 8);
    g_velux_rx_channel = 5;
    g_velux_sniff_mode = true;
    velux_transmit(f14, sizeof(f14), false, VELUX_DEFAULT_BURSTS);
    printf("{\"event\":\"velux_2w_ask_challenge_sent\",\"src\":\"%02x%02x%02x\",\"dst\":\"%02x%02x%02x\",\"channel\":5}\n",
           g_velux_2w_src[0], g_velux_2w_src[1], g_velux_2w_src[2],
           dst[0], dst[1], dst[2]);
    return;
  }

  // Send 2-Way discovery/key-request probe (cmd 0x28) across 2425/2450/2475 MHz
  // and immediately listen on ch 5 (2450 MHz) for 0x29 / 0x31 / 0x32 replies.
  if (strcmp(a0, "2w_key_req") == 0) {
    if (a1 != NULL) {
      parse_hex_bytes(a1, g_velux_2w_src, 3);
    }
    uint8_t f14[14];
    f14[0] = 0x01; f14[1] = 0x69; f14[2] = 0x6f; f14[3] = 0xc8; f14[4] = 0x10;
    f14[5] = 0x00; f14[6] = 0x00; f14[7] = 0x3b;
    memcpy(&f14[8], g_velux_2w_src, 3);
    f14[11] = 0x28;
    uint16_t crc = kermit_crc16(f14, 12);
    f14[12] = (uint8_t)(crc & 0xFF);
    f14[13] = (uint8_t)(crc >> 8);
    g_velux_rx_channel = 5;
    g_velux_sniff_mode = true;
    velux_transmit(f14, sizeof(f14), false, VELUX_DEFAULT_BURSTS);
    printf("{\"event\":\"velux_2w_key_req_sent\",\"src\":\"%02x%02x%02x\",\"channel\":5}\n",
           g_velux_2w_src[0], g_velux_2w_src[1], g_velux_2w_src[2]);
    return;
  }

  if (strcmp(a0, "set_transfer_key") == 0) {
    uint8_t tk[16];
    if (a1 == NULL || parse_hex_bytes(a1, tk, 16) != 16) {
      velux_print_error("Expected 32 hex chars for 16-byte transfer key");
      return;
    }
    memcpy(g_velux_transfer_key, tk, 16);
    g_velux_transfer_key_valid = true;
    const VeluxTkSlot_t *tk_flash = (const VeluxTkSlot_t *)VELUX_NVM_TK_SLOT_ADDR;
    if (tk_flash->magic != 0xFFFFFFFFUL) {
      // Slot already programmed: force a page rewrite (state + new key)
      g_velux_nvm_next_slot = VELUX_NVM_SLOT_COUNT;
      velux_nvm_save();
    } else {
      velux_tk_write_if_needed();
    }
    printf("{\"event\":\"velux_transfer_key\",\"transfer_key_set\":true}\n");
    return;
  }

  if (strcmp(a0, "reset_nvm") == 0) {
    velux_flash_erase_page(VELUX_NVM_FLASH_PAGE_ADDR);
    memset(&g_velux_nvm, 0, sizeof(VeluxNvmSlot_t));
    memset(g_velux_transfer_key, 0, sizeof(g_velux_transfer_key));
    g_velux_transfer_key_valid = false;
    for (uint32_t d = 0; d < VELUX_MAX_DEVICES; d++) {
      g_velux_nvm.devs[d].seq = 1;
    }
    g_velux_nvm_next_slot = 0;
    velux_nvm_save();
    printf("{\"event\":\"velux_nvm_reset\",\"status\":\"ok\"}\n");
    return;
  }

  if (strcmp(a0, "pair") == 0) {
    if (a1 != NULL && !parse_device(a1, &dev)) {
      velux_print_error("Usage: velux pair <blind|skylight>");
      return;
    }
    velux_start_pair_capture(dev);
    return;
  }

  if (strcmp(a0, "pair_tx") == 0) {
    if (!parse_device(a1, &dev)) {
      velux_print_error("Usage: velux pair_tx <blind|skylight> [new]");
      return;
    }
    velux_handle_pair_tx_arg(dev, a2);
    return;
  }

  if (strcmp(a0, "stop_pair") == 0) {
    velux_stop_pair_capture();
    printf("{\"event\":\"velux_pairing_stopped\"}\n");
    return;
  }

  if (strcmp(a0, "sniff") == 0) {
    bool on = (a1 == NULL || strcmp(a1, "on") == 0 || strcmp(a1, "1") == 0);
    g_velux_sniff_mode = on;
    if (on) {
      velux_start_fifo_rx();
    }
    printf("{\"event\":\"velux_sniff\",\"enabled\":%s,\"channel\":%u}\n",
           on ? "true" : "false", (unsigned int)g_velux_rx_channel);
    return;
  }

  if (strcmp(a0, "scan") == 0) {
    bool on = (a1 == NULL) ? true : (strcmp(a1, "on") == 0 || strcmp(a1, "1") == 0);
    g_velux_scan_mode = on;
    if (on) {
      g_velux_sniff_mode = true;
      g_last_hop_ms = RAIL_GetTime() / 1000UL;
      velux_start_fifo_rx();
    }
    printf("{\"event\":\"velux_scan\",\"enabled\":%s,\"channel\":%u}\n",
           on ? "true" : "false", (unsigned int)g_velux_rx_channel);
    return;
  }

  if (strcmp(a0, "ch") == 0 || strcmp(a0, "channel") == 0) {
    uint16_t ch = a1 ? (uint16_t)strtoul(a1, NULL, 10) : g_velux_rx_channel;
    if (ch != 0 && ch != 5 && ch != 10) {
      velux_print_error("Usage: velux ch <0|5|10> (0=2425MHz, 5=2450MHz, 10=2475MHz)");
      return;
    }
    g_velux_scan_mode = false;
    g_velux_rx_channel = ch;
    velux_start_fifo_rx();
    printf("{\"event\":\"velux_channel\",\"channel\":%u,\"freq_mhz\":%u}\n",
           (unsigned int)ch, (unsigned int)(2425 + ch * 5));
    return;
  }

  if (strcmp(a0, "setseq") == 0) {
    if (!parse_device(a1, &dev) || a2 == NULL) {
      velux_print_error("Usage: velux setseq <blind|skylight> <seq>");
      return;
    }
    uint16_t seq = (uint16_t)strtoul(a2, NULL, 0);
    g_velux_nvm.devs[dev].seq = seq;
    velux_nvm_save();
    velux_print_device_json("velux_status", dev, "setseq");
    return;
  }

  if (strcmp(a0, "setkey") == 0) {
    uint8_t key[16];
    if (!parse_device(a1, &dev) || a2 == NULL || parse_hex_bytes(a2, key, 16) != 16) {
      velux_print_error("Usage: velux setkey <blind|skylight|skylight2..15> <32-hex-key> [6-hex-addr]");
      return;
    }
    memcpy(g_velux_nvm.devs[dev].key, key, 16);
    g_velux_nvm.devs[dev].valid = 1;
    if (a3) {
      parse_hex_bytes(a3, g_velux_nvm.devs[dev].addr, 3);
    }
    velux_nvm_save();
    velux_print_device_json("velux_status", dev, "setkey");
    return;
  }

  // Device commands: "velux <device> <action> [value]" or "velux <action> <device> [value]"
  const char *cmd;
  const char *val;
  if (parse_device(a0, &dev)) {
    cmd = a1 ? a1 : "status";
    val = a2;
  } else if (parse_device(a1, &dev)) {
    cmd = a0;
    val = a2;
  } else {
    velux_print_error("Missing device. Use: velux <blind|skylight> <open|close|stop|vent|pos N|status|pair|pair_tx>");
    return;
  }

  if (strcmp(cmd, "status") == 0) {
    velux_print_device_json("velux_status", dev, "status");
  } else if (strcmp(cmd, "open") == 0 || strcmp(cmd, "up") == 0) {
    velux_exec_command(dev, 0x00, "open");
  } else if (strcmp(cmd, "close") == 0 || strcmp(cmd, "down") == 0) {
    velux_exec_command(dev, 0xC8, "close");
  } else if (strcmp(cmd, "stop") == 0 || strcmp(cmd, "my") == 0) {
    velux_exec_command(dev, 0xD2, "stop");
  } else if (strcmp(cmd, "vent") == 0 || strcmp(cmd, "half") == 0) {
    velux_exec_command(dev, 0x64, "pos");
  } else if (strcmp(cmd, "pos") == 0 || strcmp(cmd, "position") == 0) {
    uint32_t ha_pct = val ? strtoul(val, NULL, 10) : 50;
    if (ha_pct > 100) {
      ha_pct = 100;
    }
    velux_exec_command(dev, (uint8_t)(200U - ha_pct * 2U), "pos");
  } else if (strcmp(cmd, "pair") == 0) {
    velux_start_pair_capture(dev);
  } else if (strcmp(cmd, "pair_tx") == 0) {
    velux_handle_pair_tx_arg(dev, val);
  } else {
    velux_print_error("Unknown command. Use open|close|stop|vent|pos|status|pair|pair_tx|setseq|setkey|set_transfer_key|reset_nvm|stop_pair");
  }
}

// =============================================================================
// 7. Application entry points
// =============================================================================
void app_init(void)
{
  // XIAO MG24 RF switch: PB05=1 powers the switch, PB04=0 selects the
  // onboard ceramic antenna (1 = U.FL)
  sl_gpio_t rf_sw_pw  = { .port = SL_GPIO_PORT_B, .pin = 5 };
  sl_gpio_t rf_sw_sel = { .port = SL_GPIO_PORT_B, .pin = 4 };
  sl_gpio_set_pin_mode(&rf_sw_pw, SL_GPIO_MODE_PUSH_PULL, 1);
  sl_gpio_set_pin_mode(&rf_sw_sel, SL_GPIO_MODE_PUSH_PULL, 0);
  velux_led_init();

  // Hold received packets for our own drain loop and keep RAILtest's async
  // printing off so the UART never stalls RX
  rxHeld = true;
  rxProcessHeld = false;
  logLevel &= ~ASYNC_RESPONSE;

  velux_nvm_init();
  velux_imu_init();
  velux_start_fifo_rx();

  velux_print_device_json("velux_boot", 0, "boot");
  velux_print_device_json("velux_boot", 1, "boot");
}

void app_process_action(void)
{
  velux_led_service();
  uint32_t now_ms = RAIL_GetTime() / 1000UL;
  if ((uint32_t)(now_ms - g_last_sensor_ms) >= 30000UL) {
    g_last_sensor_ms = now_ms;
    velux_print_sensors_json();
  }
  // Prevent RAILtest's heldRxProcess() from consuming our packets
  rxProcessHeld = false;

  // 1. Packet mode: drain held packets into the RAM burst buffer
  while (packetsHeld > 0) {
    RAIL_RxPacketInfo_t info;
    RAIL_RxPacketHandle_t handle =
      RAIL_GetRxPacketInfo(railHandle, RAIL_RX_PACKET_HANDLE_OLDEST_COMPLETE, &info);
    if (handle == RAIL_RX_PACKET_HANDLE_INVALID) {
      break;
    }

    RAIL_RxPacketDetails_t details;
    bool have_details = (RAIL_GetRxPacketDetailsAlt(railHandle, handle, &details) == RAIL_STATUS_NO_ERROR);
    uint16_t pkt_len = info.packetBytes;
    uint32_t record_len = sizeof(BurstPacketHeader_t) + pkt_len;

    if (g_burst_write_idx + record_len <= BURST_BUFFER_SIZE) {
      BurstPacketHeader_t *hdr = (BurstPacketHeader_t *)&g_burst_buffer[g_burst_write_idx];
      hdr->timestamp_us  = have_details ? details.timeReceived.packetTime : RAIL_GetTime();
      hdr->rssi          = have_details ? details.rssi : 0;
      hdr->lqi           = have_details ? details.lqi : 0;
      hdr->length        = pkt_len;
      hdr->packet_status = (uint8_t)info.packetStatus;
      hdr->sub_phy_id    = have_details ? details.subPhyId : 0;
      hdr->freq_offset   = (int16_t)rxFreqOffset;
      hdr->channel       = channel;
      RAIL_CopyRxPacket(&g_burst_buffer[g_burst_write_idx + sizeof(BurstPacketHeader_t)], &info);
      g_burst_write_idx += record_len;
      g_burst_packet_count++;
    } else {
      g_burst_overflow = true;
    }

    RAIL_ReleaseRxPacket(railHandle, handle);
    CORE_DECLARE_IRQ_STATE;
    CORE_ENTER_CRITICAL();
    if (packetsHeld > 0) {
      packetsHeld--;
    }
    CORE_EXIT_CRITICAL();

    g_last_rx_time = RAIL_GetTime();
    g_burst_in_progress = true;
  }

  // 2. FIFO stream mode (background wall-switch sync & pairing): read raw demodulator bytes
  if (railDataConfig.rxMethod == FIFO_MODE && rxFifoManual) {
    static bool s_resynced_stage2 = false;
    if (!g_burst_in_progress) {
      s_resynced_stage2 = false;
    }

    uint16_t avail = RAIL_GetRxFifoBytesAvailable(railHandle);
    if (avail > 0) {
      uint32_t space = (g_burst_write_idx < FIFO_STREAM_CAPTURE_BYTES)
                       ? (FIFO_STREAM_CAPTURE_BYTES - g_burst_write_idx) : 0;
      uint16_t to_read = (avail > space) ? (uint16_t)space : avail;
      if (to_read > 0) {
        g_burst_write_idx += RAIL_ReadRxFifo(railHandle, &g_burst_buffer[g_burst_write_idx], to_read);
        g_last_rx_time = RAIL_GetTime();
        g_burst_in_progress = true;
      }
      if (avail > space) {
        g_burst_overflow = true;
      }
    }

    // After ~176 ms (Stage 1 captured) re-arm RX with SYNC0=0x56 so the
    // correlator locks freshly onto Stage 2
    if (g_burst_in_progress && !s_resynced_stage2 && g_burst_write_idx >= FIFO_STAGE2_RESYNC_BYTES) {
      s_resynced_stage2 = true;
      RAIL_Idle(railHandle, RAIL_IDLE_ABORT, true);
      RAIL_ResetFifo(railHandle, false, true);
      RAIL_StartRx(railHandle, channel, NULL);
      REG_MODEM_CTRL1  = 0x0052C007;
      REG_MODEM_SYNC0  = 0x56;
      REG_MODEM_TIMING = 0x08A01145;
      g_last_rx_time = RAIL_GetTime();
    }

    uint32_t timeout_us = s_resynced_stage2 ? 500000UL : BURST_IDLE_TIMEOUT_US;
    if (g_burst_in_progress
        && ((g_burst_write_idx >= FIFO_STREAM_CAPTURE_BYTES)
            || (RAIL_GetTime() - g_last_rx_time > timeout_us))) {
      RAIL_Idle(railHandle, RAIL_IDLE_ABORT, true);
      RAIL_ResetFifo(railHandle, false, true);

      dump_fifo_stream_over_serial(g_velux_pair_mode || g_velux_sniff_mode);

      g_burst_write_idx = 0;
      g_burst_in_progress = false;
      g_burst_overflow = false;
      s_resynced_stage2 = false;
      g_last_hop_ms = RAIL_GetTime() / 1000UL;
      fifo_rx_rearm();
    } else if (g_velux_scan_mode && !g_burst_in_progress
               && (uint32_t)(now_ms - g_last_hop_ms) >= 80UL) {
      g_last_hop_ms = now_ms;
      g_velux_rx_channel = (g_velux_rx_channel == 0) ? 5 : ((g_velux_rx_channel == 5) ? 10 : 0);
      channel = g_velux_rx_channel;
      fifo_rx_rearm();
    }
    return;
  }

  // 3. Packet mode: dump the burst after 120 ms of silence
  if (g_burst_in_progress && (RAIL_GetTime() - g_last_rx_time > BURST_IDLE_TIMEOUT_US)) {
    g_burst_in_progress = false;
    dump_burst_over_serial();
    g_burst_write_idx = 0;
    g_burst_packet_count = 0;
    g_burst_overflow = false;
  }
}
