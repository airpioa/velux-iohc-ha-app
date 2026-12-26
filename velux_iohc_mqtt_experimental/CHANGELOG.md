# Changelog

All notable changes to **Velux 2.4 GHz MQTT Bridge (Experimental)** are documented here.

## 2.2.1-exp.1
- Moved `s6-overlay` `user` bundle to `/etc/s6-overlay/user-bundles.d/user/` with `type=bundle` (fixes `s6-overlay 3.2.3.2` deprecation warning and AppArmor write error).

## 2.2.0-exp.1
- Switched to an official `s6-overlay` `s6-rc.d` longrun service (eliminates the `s6-rc.d is empty` startup warning while keeping Home Assistant's official Debian base image).

## 2.1.2-exp.1
- Fixed AppArmor execute permission for `bashio` (`/usr/lib/** mrix,`, `/usr/local/lib/** mrix,`).

## 2.1.1-exp.1
- Fixed AppArmor directory listing permissions (`/run/`, `/tmp/`, `/var/`, `/etc/`, `/proc/`, `/sys/`).

## 2.1.0-exp.1
- Migrated `paho-mqtt` to `CallbackAPIVersion.VERSION2` (clears startup deprecation warning).
- Added sanitized `GET /api/diagnostics` endpoint (redacts keys, `addr`, and `addr_2w` for safe bug reports).
- Added `unittest` suite (`tests/test_bridge.py`) and `ruff` linting in CI.

## 2.0.4-exp.1
- Fixed AppArmor profile permissions for `s6-overlay` `stage0` (`/run/** rwkix,`, `/command/** rix,`, `/etc/s6-overlay/** rix,`, `/sbin/** rix,`, `/usr/sbin/** rix,`).

## 2.0.3-exp.1
- Fixed AppArmor permissions for `/init` and shell scripts (`rix` instead of `ix`).

## 2.0.2-exp.1
- Added custom `apparmor.txt` profile to reach the maximum **`8 / 8`** Home Assistant Supervisor security rating.

## 2.0.1-exp.1
- Split MQTT discovery into a **Radio Bridge** device plus **one dedicated device per Velux skylight/blind** (linked via `via_device`).
- Added auto-settle timers so covers never stay stuck on `opening` / `closing` (3 s without `addr_2w`, 35 s fallback with `addr_2w`).

## 1.5.13-exp.10
- Fixed `moving: true` at `0%` / `100%` so Home Assistant cleanly reports `open` / `closed`.
- Updated `docs/PROTOCOL_24GHZ.md` and `docs/SETUP.md` with verified 2.4 GHz copy and 1-Way RX protocol details.

## 1.5.13-exp.9
- Added passive 1-Way RX (`velux_1w_rx`) with wrap-safe rolling-code auto-sync and passive 2-Way `0x00` command detection (`velux_2w_cmd_seen`).

## 1.5.13-exp.8
- Updated `velux 2w_copy` to send `0x28` to both `00 ff fb` & `00 00 3b` and reply with `0x2C` (`ctrl2=0x30`) + `0x2E 02` + `0x46`.

## 1.5.13-exp.7
- Aborted `_poll_seq` thread whenever `Sniff ON` / `2w_copy` is active.

## 1.5.13-exp.6
- Fixed `velux_transmit()` preserving `ctrl2` (`psdu[4]`) on non-LPM frames.

## 1.5.13-exp.5
- Added live-verified `velux 2w_copy` KLR 100 impersonation flow.

## 1.5.13-exp.4
- Added smart all-channel scanner (`Scan ALL Ch` / `velux scan on|off`) and logged `ch=<n>` in capture dump headers.

## 1.5.13-exp.3
- Immediately reflected `velux_channel` changes in Web UI and MQTT.

## 1.5.13-exp.2
- Paused background `2w_poll` during `Sniff ON`, accepted `0x3C` on `0x4E`, and expanded `[EXHAUSTIVE]` buffer to 48 bytes.

## 1.5.13-exp.1
- Initial Experimental channel split from `velux_iohc_mqtt`.
