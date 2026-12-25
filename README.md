# Velux 2.4 GHz MQTT Bridge (XIAO MG24) — Home Assistant Add-on

> **Disclaimer:** This is an independent, clean-room interoperability project and is **not** affiliated with, endorsed by, or supported by VELUX A/S, Somfy, or io-homecontrol. All trademarks (`VELUX®`, `io-homecontrol®`, `KLI 310/311/312`) belong to their respective owners and are used strictly for nominative fair-use identification of compatible hardware. **Motorized skylights can cause injury or severe rain/water damage if operated unattended—use at your own risk.** See [DISCLAIMER.md](DISCLAIMER.md) for full legal, statutory interoperability, and safety notices.

Home Assistant OS add-on repository for controlling **2.4 GHz Velux skylights & blinds** (AU / NZ / US / CA) using a **Seeed Studio XIAO MG24** or **XIAO MG24 Sense** (`EFR32MG24B220F1536IM48`) over USB-C with **MQTT Auto-Discovery**, **Supervisor MQTT auto-login**, **custom MQTT overrides**, and a **built-in CMSIS-DAP firmware flasher**.

[![Add repository to my Home Assistant instance.](https://my.home-assistant.io/badges/supervisor_add_addon_repository.svg)](https://my.home-assistant.io/redirect/supervisor_add_addon_repository/?repository_url=https%3A%2F%2Fgithub.com%2Fairpioa%2Fvelux-iohc-ha-addon)

## Features
- **Works with both XIAO MG24 and XIAO MG24 Sense**
  - Onboard **Board Temperature** sensor (`EMU->TEMP` die temperature) works on **every** XIAO MG24.
  - If an `LSM6DS3TR-C` IMU is detected (Sense variant), temperature/accel/gyro readings are automatically published; on non-Sense boards, the firmware cleanly reports `imu_ok: false` without slowing down boot or RF.
- **Unlimited skylights & blinds stored in Home Assistant** (`/homeassistant/velux/devices.json`) — the XIAO MG24 acts as a stateless 2.4 GHz transceiver via `velux tx_raw` / `pair_tx_raw` (no 16-device Flash limit, zero Flash wear on TX, easy backups via Home Assistant). Legacy on-board paired devices are automatically imported into `/homeassistant/velux/devices.json` on first connect!
- **Built-in Web UI (Home Assistant Ingress)** — open **Velux Bridge** right from the Home Assistant sidebar to add/rename/delete unlimited devices, set optional 2-Way status addresses, save the 1-Way transfer key, trigger pairing, test Open/Close/Stop/0–100%, check Board Temperature & Sense IMU data, toggle sniff mode, and view live JSON events!
- **Auto-discovery of paired devices** (`auto_discover_paired: true`) — any paired slot stored in the board's Flash automatically becomes a Home Assistant cover entity.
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

You can pair everything directly from the **Velux Bridge Web UI** (click **OPEN WEB UI** on the add-on page or enable **Show in sidebar**) — no serial terminal needed!

### 1. Set the 1-Way Transfer Key (one-time setup)
Either paste your 32-hex 1-Way transfer key into the **`transfer_key`** field in the add-on **Configuration** tab (applied automatically on startup), or enter it inside the **Web UI → 1-Way Transfer Key** box.
*(The 16-byte 1-Way transfer key is publicly documented in community projects such as [`rspaargaren/iohomecontrol`](https://github.com/rspaargaren/iohomecontrol).)*

### 2. Pair each device into its own slot (`blind`, `skylight`, `skylight2`..`skylight15`)
- **Option A — With a KLR 200 touchscreen (keeps KLR 200 working):**
  1. On the KLR 200: **Menu → New product → Prepare one-way control → Choose products** and select **one** skylight/blind at a time.
  2. In the **Web UI**, select the slot (`skylight`, `skylight2`, …) and click **Pair via KLR 200 / Motor (`pair_tx`)** (or run `velux pair_tx skylight`).
- **Option B — Clone an existing KLI 310 / 311 / 312 wall switch (keeps wall switch working):**
  1. In the **Web UI**, select the slot and click **Clone Remote (`pair`)** (or run `velux pair skylight`).
  2. Press the recessed **PAIR** button on the back of that remote for ~1 second.
- **Option C — Direct to motor (no remote needed):**
  1. Hold the motor's **RESET/PAIR** button ~10 s until it jogs to open its 10-minute pairing window.
  2. In the **Web UI**, select the slot and click **Pair via KLR 200 / Motor (`pair_tx`)**.

### 3. Auto-Discover in Home Assistant
With `auto_discover_paired: true` (default), every paired slot is **automatically added** as a Home Assistant cover entity right after pairing (or on add-on startup).

## Configuration Options

| Option | Default | Description |
| :--- | :--- | :--- |
| `serial_port` | `""` | USB serial picker dropdown (leave blank to auto-detect XIAO MG24) |
| `transfer_key` | `""` | Optional 32-hex 1-Way transfer key (masked; auto-applied on startup) |
| `auto_discover_paired` | `true` | Automatically add all paired board slots as Home Assistant covers |
| `flash_firmware_on_start` | `false` | Flash bundled `velux.hex` via built-in `pyocd` CMSIS-DAP flasher on startup |
| `discovery_prefix` | `homeassistant` | Home Assistant MQTT discovery prefix |
| `base_topic` | `velux` | Base MQTT topic for commands & state |
| `mqtt_host` | `""` | Custom MQTT broker host (leave blank to use Supervisor MQTT) |
| `mqtt_port` | `1883` | Custom MQTT broker port |
| `mqtt_user` | `""` | Custom MQTT username (leave blank to use Supervisor MQTT) |
| `mqtt_password` | `""` | Custom MQTT password (leave blank to use Supervisor MQTT) |
| `devices` | `[skylight, skylight2]` | List of `{ slot, name, addr_2w }` entries to auto-discover |

## Documentation
- **[Full Setup Guide (`docs/SETUP.md`)](docs/SETUP.md)** — hardware, Proxmox USB passthrough, flashing, pairing unlimited skylights/blinds, keyless live 2-Way `0x03 → 0x04` polling, auto-discovered sensors, and troubleshooting.
- **[2.4 GHz Protocol Notes (`docs/PROTOCOL_24GHZ.md`)](docs/PROTOCOL_24GHZ.md)** — PHY layer, 1-Way stateless framing, live-verified 2.4 GHz 2-Way frames (`0x00`/`0x03`/`0x04`/`0x3C`/`0x3D`/`0x31`), crypto, and serial CLI reference.

## License
Apache-2.0. Based on the clean-room `xiao-mg24-iohc-24ghz` interoperability project.
