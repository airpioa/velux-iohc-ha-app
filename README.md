# Velux 2.4 GHz MQTT Bridge (XIAO MG24) — Home Assistant Add-on

> **Disclaimer:** This is an independent, clean-room interoperability project and is **not** affiliated with, endorsed by, or supported by VELUX A/S, Somfy, or io-homecontrol. All trademarks (`VELUX®`, `io-homecontrol®`, `KLI 310/311/312`) belong to their respective owners and are used strictly for nominative fair-use identification of compatible hardware. **Motorized skylights can cause injury or severe rain/water damage if operated unattended—use at your own risk.** See [DISCLAIMER.md](DISCLAIMER.md) for full legal, statutory interoperability, and safety notices.

Home Assistant OS add-on repository for controlling **2.4 GHz Velux skylights & blinds** (AU / NZ / US / CA) using a **Seeed Studio XIAO MG24** or **XIAO MG24 Sense** (`EFR32MG24B220F1536IM48`) over USB-C with **MQTT Auto-Discovery**, **Supervisor MQTT auto-login**, **custom MQTT overrides**, and a **built-in CMSIS-DAP firmware flasher**.

[![Add repository to my Home Assistant instance.](https://my.home-assistant.io/badges/supervisor_add_addon_repository.svg)](https://my.home-assistant.io/redirect/supervisor_add_addon_repository/?repository_url=https%3A%2F%2Fgithub.com%2Fairpioa%2Fvelux-iohc-ha-addon)

## Features
- **Works with both XIAO MG24 and XIAO MG24 Sense**
  - Onboard **Board Temperature** sensor (`EMU->TEMP` die temperature) works on **every** XIAO MG24.
  - If an `LSM6DS3TR-C` IMU is detected (Sense variant), temperature/accel/gyro readings are automatically published; on non-Sense boards, the firmware cleanly reports `imu_ok: false` without slowing down boot or RF.
- **16 independent device slots** (`blind`, `skylight`, `skylight2`..`skylight15`)
- **+20 dBm TX power × 5 bursts** for long range
- **Onboard LED (`PA07`) activity pulse** on every TX (`120 ms`) and RX (`60 ms`)
- **Live 2-Way `0x04` status reply decoding** (unencrypted status updates from skylights)
- **Built-in firmware flasher** (`flash_firmware_on_start: true`) using `pyocd` over the XIAO MG24's built-in CMSIS-DAP interface (`2886:0062`) — flashes the bundled `velux.hex` directly from Home Assistant!
- **Supervisor MQTT auto-login OR custom MQTT broker config**

## Installation
1. Click the **Add repository to my Home Assistant instance** button above (or manually add `https://github.com/airpioa/velux-iohc-ha-addon` under **Settings → Add-ons → Add-on Store → ⋮ → Repositories**).
2. Install **Velux 2.4 GHz MQTT Bridge**.
3. Plug your **Seeed Studio XIAO MG24** (or **Sense**) into your Home Assistant host (if using Proxmox, pass through USB device `2886:0062`).
4. In the add-on **Configuration** tab:
   - Leave `serial_port` blank to auto-detect, **or** set your exact `/dev/serial/by-id/usb-Seeed_Studio_XIAO_MG24_...` path (recommended if you also have a Zigbee/Z-Wave USB stick on `/dev/ttyACM0`).
   - Leave `mqtt_host` / `mqtt_user` / `mqtt_password` blank to **automatically use Home Assistant Supervisor's Mosquitto broker credentials**, or fill them in to use a **custom MQTT broker**.
   - *(Optional)* Set `flash_firmware_on_start: true` for one boot to flash the bundled `velux.hex` onto a blank XIAO MG24, then turn it back to `false` (it will also automatically skip flashing on subsequent restarts if you disable it after flashing).
   - Add/rename your skylights in the `devices` list.
5. Start the add-on (enable **Start on boot** & **Watchdog**).

## Pairing Skylights & Blinds

Run these commands once over USB serial (e.g. `115200 8N1` in any serial terminal, or via `velux_ha_ctl.py`). All keys and device slots are stored permanently in the XIAO MG24's internal Flash NVM (`0x0817C000`).

### 1. Set the 1-Way Transfer Key (one-time setup)
```text
velux set_transfer_key <32-HEX-CHARS>
```
*(The 16-byte 1-Way transfer key is publicly documented in community projects such as [`rspaargaren/iohomecontrol`](https://github.com/rspaargaren/iohomecontrol).)*

### 2. Pair each device into its own slot (`blind`, `skylight`, `skylight2`..`skylight15`)
- **Option A — With a KLR 200 touchscreen (keeps KLR 200 working):**
  1. On the KLR 200: **Menu → New product → Prepare one-way control → Choose products** and select **one** skylight/blind at a time.
  2. Run:
     ```text
     velux pair_tx skylight
     velux pair_tx skylight2   # after selecting the next skylight on the KLR 200
     ```
- **Option B — Clone an existing KLI 310 / 311 / 312 wall switch (keeps wall switch working):**
  1. Run:
     ```text
     velux pair skylight
     ```
  2. Press the recessed **PAIR** button on the back of that remote for ~1 second.
- **Option C — Direct to motor (no remote needed):**
  1. Put the motor into its 10-minute pairing window (hold the motor's **RESET/PAIR** button ~10 s until it jogs).
  2. Run `velux pair_tx skylight` (repeat with `skylight2`, `skylight3`, … for each motor).

### 3. Verify & Auto-Discover in Home Assistant
```text
velux status
```
With `auto_discover_paired: true` (default), every paired slot is **automatically added** as a Home Assistant cover entity the next time the add-on starts.

## Configuration Options

| Option | Default | Description |
| :--- | :--- | :--- |
| `serial_port` | `""` | USB serial path (recommended: `/dev/serial/by-id/usb-Seeed_Studio_XIAO_MG24_...`) |
| `flash_firmware_on_start` | `false` | Flash bundled `velux.hex` via built-in `pyocd` CMSIS-DAP flasher on startup |
| `discovery_prefix` | `homeassistant` | Home Assistant MQTT discovery prefix |
| `base_topic` | `velux` | Base MQTT topic for commands & state |
| `mqtt_host` | `""` | Custom MQTT broker host (leave blank to use Supervisor MQTT) |
| `mqtt_port` | `1883` | Custom MQTT broker port |
| `mqtt_user` | `""` | Custom MQTT username (leave blank to use Supervisor MQTT) |
| `mqtt_password` | `""` | Custom MQTT password (leave blank to use Supervisor MQTT) |
| `devices` | `[skylight, skylight2]` | List of `{ slot, name, addr_2w }` entries to auto-discover |

## License
Apache-2.0. Based on the clean-room `xiao-mg24-iohc-24ghz` interoperability project.
