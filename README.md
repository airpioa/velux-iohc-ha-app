# Velux 2.4 GHz MQTT Bridge (XIAO MG24) — Home Assistant App

> **Disclaimer:** This is an independent, clean-room interoperability project and is **not** affiliated with, endorsed by, or supported by VELUX A/S, Somfy, or io-homecontrol. All trademarks (`VELUX®`, `io-homecontrol®`, `KLI 310/311/312`) belong to their respective owners and are used strictly for nominative fair-use identification of compatible hardware. **Motorized skylights can cause injury or severe rain/water damage if operated unattended—use at your own risk.** See [DISCLAIMER.md](DISCLAIMER.md) for full legal, statutory interoperability, and safety notices.

Home Assistant OS repository for controlling **2.4 GHz Velux skylights & blinds** (`2425 / 2450 / 2475 MHz` — **AU / NZ / US / CA**, not EU 868 MHz) using a **Seeed Studio XIAO MG24** or **XIAO MG24 Sense** (`EFR32MG24B220F1536IM48`) over USB-C.

[![Add repository to my Home Assistant instance.](https://my.home-assistant.io/badges/supervisor_add_addon_repository.svg)](https://my.home-assistant.io/redirect/supervisor_add_addon_repository/?repository_url=https%3A%2F%2Fgithub.com%2Fairpioa%2Fvelux-iohc-ha-app)

## Channels (Both on `main`)
- **Beta (`velux_iohc_mqtt`):** recommended channel (`v2.2.0`, **`8 / 8`** Supervisor security rating).
- **Experimental (`velux_iohc_mqtt_experimental`):** testing channel for bleeding-edge 2-Way / RF fixes (`2.2.0-exp.1`).
- *(Run only **one** channel at a time on a single XIAO MG24.)*

## Features
- **Max `8 / 8` Home Assistant Security Rating:** custom least-privilege `apparmor.txt` profile + Ingress Web UI + official `s6-rc.d` longrun service on top of Home Assistant's official Debian base image.
- **Separate MQTT devices:** creates a **Radio Bridge** device (temperature, uptime, TX/RX counts, RSSI, channel, optional Sense IMU) plus **one dedicated MQTT device per Velux skylight/blind** (cover + numeric `%` Position sensor, linked via `via_device`).
- **Auto-settle `opening` / `closing` states:** covers never stay stuck on `opening` / `closing` (3 s without `addr_2w`, 35 s fallback with `addr_2w`, cancelled immediately on live `0x04` updates).
- **Smart all-channel scanner (`Scan ALL Ch`):** hops `Ch 0 → Ch 5 → Ch 10` every 80 ms when idle, locks onto active bursts, and pauses `2w_poll` automatically while scanning/sniffing.
- **Passive 1-Way & 2-Way RX sync:** overheard 1-Way frames (`velux_1w_rx`) update Home Assistant state and advance rolling sequence codes (`seq + 1`, wrap-safe); overheard 2-Way `0x00` commands and `0x04` status replies update cover state live.
- **Keyless live 2-Way status polling (`0x03 → 0x04`):** reads `0–100%` position replies without needing a 2-Way System Key.
- **Unlimited skylights & blinds** stored locally in `/homeassistant/velux/devices.json` (stateless `+20 dBm` 1-Way TX via `tx_raw` / `pair_tx_raw`).
- **Built-in CMSIS-DAP firmware flasher (`pyocd`):** toggle `flash_firmware_on_start: true` for one boot to flash the bundled `velux.hex` directly from Home Assistant.
- **Sanitized diagnostics (`GET /api/diagnostics`)** & in-app **`CHANGELOG.md`**.
- **Works with both XIAO MG24 and XIAO MG24 Sense** (`EMU->TEMP` die temperature on all variants; `LSM6DS3TR-C` IMU auto-probed cleanly).

## Installation
1. Click **Add repository to my Home Assistant instance** above (or manually add `https://github.com/airpioa/velux-iohc-ha-app` under **Settings → Add-ons → Add-on Store → ⋮ → Repositories**).
2. Install **Velux 2.4 GHz MQTT Bridge (Beta)**.
3. Plug your **Seeed Studio XIAO MG24** (or **Sense**) into your Home Assistant host (if using Proxmox, pass through USB device `2886:0062`).
4. In **Configuration**:
   - Leave `serial_port` blank to auto-detect, **or** pick your `/dev/serial/by-id/usb-Seeed_Studio_XIAO_MG24_...` path.
   - Leave `mqtt_host` / `mqtt_user` / `mqtt_password` blank to **auto-use Supervisor's Mosquitto broker**, or fill them in for a custom broker.
   - *(Optional)* Set `flash_firmware_on_start: true` for one boot to flash the bundled `velux.hex`, then set it back to `false`.
5. Start the app (enable **Start on boot** & **Watchdog**), then open **Velux Bridge** from the sidebar to enter your 1-Way transfer key and pair your skylights/blinds.

## Documentation
- **[Full Setup Guide (`docs/SETUP.md`)](docs/SETUP.md)** — hardware, Proxmox USB passthrough, flashing, pairing, keyless 2-Way polling, passive 1W/2W sync, and troubleshooting.
- **[2.4 GHz Protocol Notes (`docs/PROTOCOL_24GHZ.md`)](docs/PROTOCOL_24GHZ.md)** — PHY layer, 1-Way/2-Way framing, live-verified KLR 200 ↔ KLR 100 copy sequence, passive 1-Way LPM layout, and serial CLI reference.
- **[Firmware Source (`firmware/README.md`)](firmware/README.md)** — EFR32MG24 Simplicity SDK `2026.12.0` sources, patches, and build scripts (`scripts/`).
- **[Contributing (`CONTRIBUTING.md`)](CONTRIBUTING.md)** · **[Security Policy (`SECURITY.md`)](SECURITY.md)** · **[Disclaimer (`DISCLAIMER.md`)](DISCLAIMER.md)**

## License
Apache-2.0. Based on the clean-room `xiao-mg24-iohc-24ghz` interoperability project (with 2-Way framing & crypto reference from `rspaargaren/iown-home`).
