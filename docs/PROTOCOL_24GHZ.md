# 2.4 GHz `io-homecontrol` Protocol Notes (EFR32MG24)

Clean-room interoperability notes documenting both the **1-Way** and **live-verified 2-Way** frames observed over **2.4 GHz** (`AU / NZ / US / CA` Velux hardware) using a Seeed Studio XIAO MG24 (`EFR32MG24B220F1536IM48`).

---

## 1. Physical Layer (2.4 GHz O-QPSK)
| Parameter | Value |
| :--- | :--- |
| Modulation | O-QPSK (`250 kbps`, `2 Mcps` DSSS) |
| Channels | `ch 0` = **2425 MHz**, `ch 5` = **2450 MHz**, `ch 10` = **2475 MHz** (`5 MHz` spacing) |
| Sync Word (SFD) | 1-byte **`0x56`** (non-standard; standard 802.15.4 uses `0xA7`) |
| DSSS Polarity | Inverted `Z2 × Z8` chip phase permutation |
| Frame Check | **CRC-16/KERMIT** (polynomial `0x8408` reflected, init `0x0000`, LSB-first) |
| HFXO Crystal | `39.0 MHz`, `SL_DEVICE_INIT_HFXO_CTUNE = 140` on XIAO MG24 |
| Wake-up Beacons | 5-byte countdown frames (`00 00 <idx> <crc 2B>`) on a `1000 µs` grid |

> Hardware CRC overwrite (`FRC_FCD0..FCD3`) is disabled in `autogen/rail_config.c` so software CRC-16/KERMIT is transmitted verbatim.

---

## 2. Common Frame Header (1-Way & 2-Way)
All frames begin with the 3-byte protocol signature `01 69 6f` (`\x01io`):

```text
Byte:   0    1    2    3     4      5..7        8..10       11     12..N-3   N-2..N-1
      +----+----+----+-----+----+-----------+-----------+-------+-----------+--------+
      | 01 | 69 | 6f | c1  | 00 |  dst (3B) |  src (3B) |  cmd  |  payload  | CRC16  |
      +----+----+----+-----+----+-----------+-----------+-------+-----------+--------+
```

- **Verified 2-Way byte order** (from live `2425 MHz` and `2450 MHz` captures):
  - Bytes `5..7` = **destination** address (`dst`)
  - Bytes `8..10` = **source** address (`src`)
- Position encoding (`main0`):
  - `0x00` = **100% open**
  - `0xC8` (`200`) = **0% closed**
  - `0xD2` (`210`) = **Stop**
  - Conversion: `ha_pct = 100 - (main0 * 100) / 200`

---

## 3. 1-Way Frames (Stateless `tx_raw` / `pair_tx_raw`)
1. **Key Transfer (`cmd 0x30`, 34 bytes):**
   ```text
   01 69 6f fc 00 <class 2B> <src 3B> 30 <enc_key 16B> 01 01 <seq 2B> <crc 2B>
   ```
   - Broadcast class: `00 7f` (blind), `01 3f` (skylight / window opener).
   - `enc_key = system_key XOR AES-128-ECB(TRANSFER_KEY, repeat(src, 16))`.
2. **Stage 1 — Non-LPM Pre-Command (30 bytes):**
   - `ctrl1 = 0xf8`, `appli = 00 01 61 d4 00 80 c8 00 00`, `seq` (`2B`), 6-byte 1-Way HMAC, `crc` (`2B`).
3. **Stage 2 — LPM Command (28 bytes):**
   - `ctrl1 = 0xf6`, `class = 00 3f`, `appli = 00 01 61 <main0> 00 00 00`, `seq + 1` (`2B`), 6-byte 1-Way HMAC, `crc` (`2B`).
4. **Stateless Firmware Commands:**
   - `velux tx_raw <blind|skylight> <6-hex-addr> <32-hex-key> <seq> <main0>`
   - `velux pair_tx_raw <blind|skylight> <6-hex-addr> <32-hex-key> <seq>`

---

## 4. 2-Way Frames (Live-Verified on 2425 / 2450 MHz)
The 2.4 GHz 2-Way framing matches the documented EU 868 MHz `io-homecontrol` 2-Way protocol:

| Cmd | Len | `ctrl1` | Direction | Purpose | Auth Required? |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `0x00` | 20 B | `0x4e` | Controller → Motor | `ACTIVATE` command (`01 63 <main0> 00 00 00`) | **Yes** (`0x3C` / `0x3D`) |
| `0x3C` | 20 B | `0x0e` | Motor → Controller | 6-byte random challenge nonce | No |
| `0x3D` | 20 B | `0x0e` | Controller → Motor | 6-byte AES-128 HMAC response (`~4.6 ms` after `0x3C`) | **Yes** (2W System Key) |
| `0x03` | 17 B | `0x4b` | Controller → Motor | `STATUS_POLL` (`03 02 00 00`) | **No** (keyless!) |
| `0x04` | 20 B | `0x8e` | Motor → Controller | `STATUS_REPLY` (`04 <status> <hi> <main0> <moving> 00 00`) | **No** (unencrypted!) |
| `0x31` | 14 B / 30+ B | `0x08` / `0x0e` | Controller ↔ Pad | `ASK_CHALLENGE` (short) / 2W Key Transfer (with 16B `enc_key`) | Transfer Key |
| `0x28` | 14 B | `0xC8` (`ctrl2=0x10`) | New Pad → Broadcast | `DISCOVER` (`dst=00 ff fb` or `00 00 3b`) on `ch 0` | No |
| `0x29` | 23 B | `0xD1` (`ctrl2=0x08`) | Controller → New Pad | `DISCOVER_ACTUATOR_ANSWER` (`ff c0 <pad> 01 cc 00 00`) on `ch 0` | No |
| `0x2C` | 14 B | `0x48` (`ctrl2=0x30`) | New Pad → Controller | `DISCOVER_ACTUATOR_CONFIRM` on `ch 0` | No |
| `0x2E` | 15 B | `0x49` (`ctrl2=0x30`) | New Pad → Controller | Discovery follow-up (`payload=0x02`) on `ch 0` | No |
| `0xFE` | 15 B | `0x89` (`ctrl2=0x08`) | Controller → New Pad | Ack (`payload=0x80`) on `ch 0` | No |
| `0x46` | 23 B | `0x51` (`ctrl2=0x00`) | New Pad → Controller | `UPLOAD_CONFIG` (`01 00 00 00 03 00 00 00 00`) on `ch 0` | No |
| `0x47` | 18 B | `0x8C` (`ctrl2=0x00`) | Controller → New Pad | `DOWNLOAD_CONFIG` ack (`00 00 00 00`) on `ch 5` | No |
| `0x32` | 30 B | `0x18` (`ctrl2=0x04`) | Controller → New Pad | Encrypted 16B 2-Way System Key transfer on `ch 5` | Transfer Key + `0x3C` |

### Verified 2.4 GHz KLR 200 ↔ KLR 100 Copy Handshake
Captured live between two 2.4 GHz pads (`KLR 200` sender + `KLR 100` receiver):
1. **Ch 0 (`2425 MHz`):** `0x28` (`dst=00 ff fb` / `00 00 3b`, `ctrl1=0xC8`, `ctrl2=0x10`) → `0x29` answer → `0x2C` (`ctrl2=0x30`) → `0x2E 02` (`ctrl1=0x49, ctrl2=0x30`) → `0xFE 80` ack → `0x46` config request.
2. **Ch 5 (`2450 MHz`):** `0x47` config ack → **`0x32`** (`PHR=0x1E`, 30 bytes carrying the 16-byte encrypted 2-Way System Key).

> **TX note:** Non-LPM transmissions must preserve `psdu[4]` (`ctrl2`) verbatim — earlier firmware builds overwrote `ctrl2` with `0x00` on non-LPM frames, causing `0x28` (`ctrl2=0x10`) and `0x2C` (`ctrl2=0x30`) to be ignored.

### Passive 1-Way RX & Rolling Code Sync
Overheard 28-byte LPM 1-Way frames (`PHR=0x1C`, `(ctrl1 & 0x3F) == 0x36`, `appli = 00 01 61`):
- `psdu[8..10]` = source address (`addr`)
- `psdu[14]` = `main0` (`0x00` = 100% open, `0xC8` = 0% closed, `0xD2` = stop)
- `psdu[18..19]` = 16-bit big-endian rolling sequence code (`seq`)

The firmware emits `velux_1w_rx` so the add-on updates both Home Assistant state and the stored rolling counter (`seq + 1`, wrap-safe).

### Keyless Live Position Polling (`0x03 → 0x04`)
Because `0x03` (`STATUS_POLL`) and `0x04` (`STATUS_REPLY`) require **no challenge and no System Key**, the bridge sends:
```text
01 69 6f 4b 00 <dst 3B> <src 3B> 03 02 00 00 <crc 2B>
```
The motor responds ~`3.6 ms` later with:
```text
01 69 6f 8e 00 <src 3B> <dst 3B> 04 <status> <hi> <main0> <moving> 00 00 <crc 2B>
```
Firmware emits:
```json
{"event":"velux_2w_status","src":"<hex>","dst":"<hex>","status":4,"main0":107,"position":47,"moving":true}
```

### 2-Way Cryptography (from `rspaargaren/iown-home`)
- **2-Way IV (`16B`):**
  - `iv[0..7]` = first 8 bytes of `frame_data` (padded with `0x55`)
  - `iv[8..9]` = `chksum1, chksum2` (`iohc_checksum_step`)
  - `iv[10..15]` = 6-byte `challenge`
- **2-Way HMAC (`6B`):** first 6 bytes of `AES-128-ECB(system_key, iv)`
- **2-Way Key Wrap / Unwrap (`16B`):** `enc_key = system_key XOR AES-128-ECB(TRANSFER_KEY, [0x55 * 10 | challenge])`

---

## 5. Firmware Serial CLI Summary (`115200 8N1`)
| Command | Description |
| :--- | :--- |
| `velux status` | Print JSON state for legacy NVM slots |
| `velux sensors` | Print `die_temp_c`, `uptime_s`, `tx_count`, `rx_crc_ok`, `rssi_dbm`, `channel`, and IMU data |
| `velux ch <0\|5\|10>` | Switch RX channel (`2425 / 2450 / 2475 MHz`) |
| `velux sniff <on\|off>` | Toggle verbose raw `[HOP]` / `[EXHAUSTIVE]` frame dumps (pauses `2w_poll`) |
| `velux scan <on\|off>` | Smart channel scanner (`0 → 5 → 10` every 80 ms when idle; holds on active bursts) |
| `velux 2w_copy [6-hex-src]` | Impersonate KLR 100 copy handshake (`0x28 → 0x29 → 0x2C+0x2E+0x46 → ch 5`) |
| `velux set_transfer_key <32-hex>` | Save 1-Way transfer key in Flash NVM |
| `velux set_2w_key <32-hex> [6-hex-src]` | Load 2-Way System Key into RAM |
| `velux tx_raw <blind\|skylight> <addr> <key> <seq> <main0>` | Stateless 1-Way command TX |
| `velux pair_tx_raw <blind\|skylight> <addr> <key> <seq>` | Stateless 1-Way pairing TX |
| `velux 2w_poll <dst> [src]` | Send keyless `0x03` status poll on `ch 5` |
| `velux 2w_pair` | Arm `ch 5` `copy_mode` auto-responder (`0x31 → 0x3C → 0x32`) |
| `velux 2w_decrypt_key <32-hex-enc> <12-hex-chal>` | Unwrap encrypted 2-Way System Key on-chip |
