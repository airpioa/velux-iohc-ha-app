# Changelog

All notable changes to **Velux 2.4 GHz MQTT Bridge (Beta)** are documented here.

## 2.2.1
- Moved `s6-overlay` `user` bundle to `/etc/s6-overlay/user-bundles.d/user/` with `type=bundle` (fixes `s6-overlay 3.2.3.2` deprecation warning and AppArmor write error).

## 2.2.0
- Switched to an official `s6-overlay` `s6-rc.d` longrun service (eliminates the `s6-rc.d is empty` startup warning while keeping Home Assistant's official Debian base image).

## 2.1.2
- Fixed AppArmor execute permission for `bashio` (`/usr/lib/** mrix,`, `/usr/local/lib/** mrix,`).

## 2.1.1
- Fixed AppArmor directory listing permissions (`/run/`, `/tmp/`, `/var/`, `/etc/`, `/proc/`, `/sys/`).

## 2.1.0
- Migrated `paho-mqtt` to `CallbackAPIVersion.VERSION2` (clears startup deprecation warning).
- Added sanitized `GET /api/diagnostics` endpoint (redacts keys, `addr`, and `addr_2w` for safe bug reports).
- Added `unittest` suite (`tests/test_bridge.py`) and `ruff` linting in CI.

## 2.0.4
- Fixed AppArmor profile permissions for `s6-overlay` `stage0` (`/run/** rwkix,`, `/command/** rix,`, `/etc/s6-overlay/** rix,`, `/sbin/** rix,`, `/usr/sbin/** rix,`).

## 2.0.3
- Fixed AppArmor permissions for `/init` and shell scripts (`rix` instead of `ix`).

## 2.0.2
- Added custom `apparmor.txt` profile to reach the maximum **`8 / 8`** Home Assistant Supervisor security rating.

## 2.0.1
- Split MQTT discovery into a **Radio Bridge** device plus **one dedicated device per Velux skylight/blind** (linked via `via_device`).
- Added auto-settle timers so covers never stay stuck on `opening` / `closing` (3 s without `addr_2w`, 35 s fallback with `addr_2w`).

## 2.0.0
- Promoted verified Experimental features to Beta:
  - Smart all-channel scanner (`Scan ALL Ch` / `velux scan on|off`, hops `Ch 0 → Ch 5 → Ch 10`, pauses `2w_poll`).
  - Passive 1-Way RX (`velux_1w_rx`) with wrap-safe rolling-code auto-sync (`seq + 1`).
  - Passive 2-Way command detection (`velux_2w_cmd_seen`) alongside `0x04` `velux_2w_status`.
  - Fixed `moving: true` at `0%` / `100%` so Home Assistant cleanly settles to `open` / `closed`.
  - Instant Web UI & MQTT updates on `velux_channel`.
  - Preserved `ctrl2` (`psdu[4]`) on non-LPM TX and added live-verified `velux 2w_copy` KLR 100 impersonation flow.

## 1.5.13-beta.1
- Added `url:` field to `config.yaml`, marked `stage: experimental`, and added side-by-side Experimental channel.

## 1.5.12
- Keyless 2-Way `0x03 → 0x04` status polling, full bridge sensors (`EMU->TEMP` die temp, uptime, TX count, RX CRC-OK, RSSI, channel, optional Sense IMU), `docs/SETUP.md`, and `docs/PROTOCOL_24GHZ.md`.
