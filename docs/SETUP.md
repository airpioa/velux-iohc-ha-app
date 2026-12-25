# Full Setup Guide — Velux 2.4 GHz MQTT Bridge (`XIAO MG24`)

This guide takes you from a brand-new **Seeed Studio XIAO MG24** (standard or **Sense**) to full Home Assistant control with **unlimited skylights & blinds**, **MQTT Auto-Discovery**, **board sensors**, and **keyless live 2-Way `0x03 → 0x04` `%` status polling**.

---

## 1. Hardware Requirements
- **Seeed Studio XIAO MG24** or **XIAO MG24 Sense** (`EFR32MG24B220F1536IM48`)
- **USB-C *data* cable** (charge-only cables will not expose `/dev/ttyACM*` or CMSIS-DAP)
- *(Optional)* External 2.4 GHz U.FL antenna for longer indoor range
- Remove the board from its **shipping foam** before powering it on (ESD foam can be slightly conductive, traps heat at `+20 dBm`, and attenuates 2.4 GHz RF). Place it on a non-conductive surface or in a plastic enclosure.

---

## 2. Proxmox USB Passthrough (Skip if Bare-Metal HAOS)
1. Plug the XIAO MG24 into your Proxmox host.
2. In Proxmox Web UI: **VM → Hardware → Add → USB Device → Use USB Vendor/Device ID**.
3. Select **`Seeed Studio XIAO MG24 (2886:0062)`** and click **Add**.

---

## 3. Install the Home Assistant Add-on
1. Add the repository:
   - Click the **Add repository to my Home Assistant instance** button in [`README.md`](../README.md), **or**
   - Go to **Settings → Add-ons → Add-on Store → ⋮ → Repositories** and add:
     `https://github.com/airpioa/velux-iohc-ha-addon`
2. Open **Velux 2.4 GHz MQTT Bridge** and click **Install**.
   - The add-on uses Home Assistant's **Debian bookworm** base image so `pyocd` installs from fast prebuilt ARM/x64 wheels.
3. On the **Info** tab, enable:
   - **Start on boot**
   - **Watchdog**
   - **Show in sidebar** *(adds **Velux Bridge** to your Home Assistant sidebar)*

---

## 4. Configuration Options
Open **Settings → Add-ons → Velux 2.4 GHz MQTT Bridge → Configuration**:

| Option | Default | Notes |
| :--- | :--- | :--- |
| `serial_port` | `""` | Dropdown picker (`device(subsystem=tty)?`). Leave blank to auto-detect `*XIAO_MG24*` / `*Seeed*`, or pick your exact `/dev/serial/by-id/usb-Seeed_Studio_...` path (recommended if you also have a Zigbee/Z-Wave stick on `/dev/ttyACM0`). |
| `transfer_key` | `""` | Optional 32-hex 1-Way transfer key (masked). Auto-applied on startup and saved in `/homeassistant/velux/keys.json`. |
| `key_2w` | `""` | Optional 32-hex 2-Way System Key (masked, if you already have one). |
| `src_2w` | `""` | Optional 6-hex 2-Way controller address used by `2w_poll` (auto-learned from overheard `0x04` replies!). |
| `flash_firmware_on_start` | `false` | Set `true` **for one restart** to flash the bundled `firmware/velux.hex` over CMSIS-DAP using `pyocd`. Set back to `false` afterward for instant restarts. |
| `auto_discover_paired` | `true` | Auto-imports any legacy on-board NVM pairings into `/homeassistant/velux/devices.json` (unless deleted — deleted addresses are saved in `ignored_addrs` so they never respawn). |
| `discovery_prefix` | `homeassistant` | MQTT discovery prefix. |
| `base_topic` | `velux` | Base MQTT topic. |
| `mqtt_host` / `mqtt_port` / `mqtt_user` / `mqtt_password` | blank / `1883` | Leave blank to automatically use **Supervisor's Mosquitto broker credentials**, or fill in to connect to a custom MQTT broker. |

---

## 5. Flash the Firmware (First Time or After Firmware Updates)
1. Set **`flash_firmware_on_start: true`**, click **Save**, and **Restart** the add-on.
2. Check **Logs** until you see:
   ```text
   Firmware flash complete! Waiting 3s for USB serial re-enumeration...
   ```
   *(If the board already matches the bundled firmware, `pyocd` skips erasing automatically and reports `identical 262144 bytes`.)*
3. Set **`flash_firmware_on_start: false`**, click **Save**.

---

## 6. One-Time Transfer Key Setup
Open **Velux Bridge** from the sidebar:
1. Paste the publicly documented 32-hex 1-Way `io-homecontrol` transfer key (see [`rspaargaren/iohomecontrol`](https://github.com/rspaargaren/iohomecontrol)) into **Keys → 1-Way Transfer Key**.
2. Click **Save 1W**.
   - The key is saved to both the XIAO MG24 Flash NVM and `/homeassistant/velux/keys.json` (reloaded automatically on every reboot).
   - Confirm the **`1W Key: Set`** badge turns green.

---

## 7. Pair Unlimited Skylights & Blinds
All devices are stored inside **`/homeassistant/velux/devices.json`** (accessible in Home Assistant's **File editor** and backed up automatically with HA backups). There is **no 16-device limit**.

### Option A — With a KLR 200 Touchscreen *(keeps KLR 200 working)*
1. On the KLR 200: **Menu → New product → Prepare one-way control → Choose products**.
2. Select **only one** skylight/blind and wait for the 10-minute pairing prompt.
3. In **Velux Bridge → Add New Skylight or Blind**:
   - Enter a friendly name (e.g. `Kitchen Skylight`).
   - Select **Skylight** or **Blind**.
   - Click **Add & Pair via KLR 200 / Motor**.
4. Immediately test **Open / Stop / Close**.
5. Close the prompt on the KLR 200, then repeat for each additional skylight/blind.

### Option B — Clone an Existing KLI 310/311/312 Wall Switch *(keeps switch working)*
1. Click **Clone Remote (pair)** in **Velux Bridge**.
2. Press the recessed **PAIR** button on the back of that wall switch for ~1 second.

### Option C — Direct to Motor *(no remote needed)*
1. Hold the motor's physical **RESET/PAIR** button ~10 seconds until it jogs. *(Clears existing pairings on that motor.)*
2. Click **Add & Pair via KLR 200 / Motor**.

---

## 8. Enable Keyless Live 2-Way Position Polling (`0x03 → 0x04`)
Even without extracting a KLR 200's 2-Way System Key, you can get **real live `0–100%` position updates**:
1. Operate each skylight once with your **KLR 200** while watching **Velux Bridge → Live Board Events**.
2. You will see:
   ```json
   {"event":"velux_2w_status","src":"<ctrl-addr>","dst":"<skylight-addr>","status":4,"main0":107,"position":47,"moving":true}
   ```
   - The add-on **automatically saves** `src_2w` and `seen_2w_addrs` into `/homeassistant/velux/keys.json`.
3. Paste that skylight's 6-hex `<skylight-addr>` into its **`2W addr`** box in the Web UI and click **Save**.
4. From now on:
   - Every **Open / Close** command publishes `opening` / `closing` and burst-polls `0x03` at `+2s, +6s, +12s, +20s, +30s`.
   - A background loop also polls every **30 seconds**.
   - Any overheard `0x04` reply updates both the **cover entity** and the numeric **`<Name> Position` (`%`)** sensor live!

---

## 9. Auto-Discovered Home Assistant Entities
Under **Settings → Devices & Services → MQTT → Velux 2.4 GHz Bridge (XIAO MG24)**:
- **Per device:**
  - `cover.<name>` (`OPEN` / `CLOSE` / `STOP` / `0–100%` slider + live `opening` / `closing` / `open` / `closed` state)
  - `sensor.<name>_position` (`%`, numeric measurement)
- **Bridge sensors (standard & Sense boards):**
  - `Board Temperature` (`°C`, internal `EMU->TEMP`)
  - `Bridge Uptime` (`s`)
  - `RF TX Count`
  - `RF RX CRC-OK`
  - `RF RSSI` (`dBm`)
  - `RF RX Channel` (`0` / `5` / `10`)
- **XIAO MG24 Sense extras (auto-discovered only if IMU ACKs):**
  - `IMU Temperature`, `IMU Accel X/Y/Z` (`mg`), `IMU Gyro X/Y/Z` (`°/s`)

---

## 10. Troubleshooting
- **Board not found:** Verify you are using a USB **data** cable and check `ls -la /dev/serial/by-id/` in HA Terminal.
- **Skylight doesn't respond from far away:** The firmware runs at **`+20 dBm × 5 bursts`**, but the onboard ceramic antenna is small — use a USB extension cable to place the board closer/away from metal racks and USB 3.0 noise, or attach a 2.4 GHz U.FL antenna.
- **Deleted devices reappearing on reboot:** Fixed in `v1.5.7+` via `ignored_addrs` in `/homeassistant/velux/keys.json`.
- **KLR 200 shows error `0x0000001C`:** Power-cycle the KLR 200 batteries (and skylight if needed) for 10 s; avoid sending `0x28`/`0x31` probes to a live working KLR 200.

---

## 11. Add-on Channels (Beta vs Experimental)
Both add-on channels live side-by-side on the `main` branch:
- **Beta (`velux_iohc_mqtt`):** stable baseline (`stage: experimental` until live 2-Way issues are resolved).
- **Experimental (`velux_iohc_mqtt_experimental`):** testing channel for new RF/2-Way fixes (smart `Scan ALL Ch` scanner, `velux 2w_copy`, passive 1W/2W RX sync + rolling code updates).
- Only run **one** add-on at a time on a single XIAO MG24.

## 12. Passive 1-Way & 2-Way Sync
- **1-Way remotes:** Any overheard `0xF6` (28 B) or `0xF8` (30 B) frame matching a device in `/homeassistant/velux/devices.json` emits `velux_1w_rx`, advancing its rolling code (`seq`) and updating Home Assistant position/state.
- **2-Way remotes:** Overheard `0x00` commands emit `velux_2w_cmd_seen` (`opening`/`closing`), and `0x04` status replies emit `velux_2w_status` (`0–100%`). Use **`Scan ALL Ch`** to monitor all three channels (`0 / 5 / 10`), and note `2w_poll` pauses automatically while `Sniff ON` or `Scan ALL Ch` is active.
