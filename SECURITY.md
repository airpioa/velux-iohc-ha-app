# Security Policy

## Supported Versions

Only the latest `2.x` releases of **Velux 2.4 GHz MQTT Bridge** (Beta & Experimental) receive security fixes and bug fixes.

| Version | Supported |
| ------- | --------- |
| 2.x     | :white_check_mark: |
| < 2.0.0 | :x: |

## Reporting a Vulnerability

**Please do not report security vulnerabilities in public GitHub issues or forum posts.**

Instead, please report them privately using **GitHub Private Vulnerability Reporting**:
1. Go to the **Security** tab of `airpioa/velux-iohc-ha-app`.
2. Click **Report a vulnerability**.
3. Include a clear description, add-on version, and steps to reproduce. *(You can also attach the sanitized output of `GET /api/diagnostics`.)*

If you are unsure whether something is a security issue (for example, accidental exposure of Home Assistant Ingress/MQTT endpoints, command injection in the serial bridge, AppArmor bypasses, unsafe firmware flashing, or unexpected motor actuation), report it privately first.

## What Is *In* Scope
- Issues in either add-on (`velux_iohc_mqtt` or `velux_iohc_mqtt_experimental`), the Ingress Web UI, or the MQTT bridge (e.g., injection, auth/exposure bugs, path traversal, secret leakage in logs or diagnostics).
- Issues in `apparmor.txt` or `rootfs/etc/s6-overlay/` that weaken container isolation.
- Issues in the bundled firmware (`firmware/app.c` / `velux.hex`) that could cause unintended motor movement, unsafe RF behavior, or crashes.
- Accidental personal keys or credentials committed to the repository.

## What Is *Out* Scope
- Inherent design limitations of the `io-homecontrol` protocol itself (such as unencrypted `0x03`/`0x04` status frames or 1-Way replay/no-ACK behavior).
- Issues caused by exposing Home Assistant or your MQTT broker directly to the public internet without authentication/TLS.
- Unauthorized physical access to your own USB-C XIAO MG24 or Home Assistant host.
- Requests to extract or share proprietary vendor keys or bypass hardware protections.

## Never Share Private Secrets
When reporting issues, **do not include** your personal:
- 32-hex 1-Way transfer key or 2-Way System Key
- Device keys from `/homeassistant/velux/devices.json`
- Personal 6-hex motor/controller addresses (`addr`, `addr_2w`, `src_2w`)
- MQTT usernames, passwords, or Home Assistant tokens

## Safety Note
Motorized skylights and blinds can cause injury or rain/water damage if operated unexpectedly. Treat any bug that could trigger unintended movement as high priority. See [DISCLAIMER.md](DISCLAIMER.md) for full safety and legal notices.
