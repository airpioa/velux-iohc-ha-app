# Security Policy

## Supported Versions

Only the latest `1.5.x` release of the **Velux 2.4 GHz MQTT Bridge** add-on receives security fixes and bug fixes.

| Version | Supported |
| ------- | --------- |
| 1.5.x   | :white_check_mark: |
| < 1.5.0 | :x: |

## Reporting a Vulnerability

**Please do not report security vulnerabilities in public GitHub issues or forum posts.**

Instead, please report them privately using **GitHub Private Vulnerability Reporting**:
1. Go to the **Security** tab of this repository.
2. Click **Report a vulnerability**.
3. Include a clear description, add-on version, and steps to reproduce.

If you are unsure whether something is a security issue (for example, accidental exposure of Home Assistant Ingress/MQTT endpoints, command injection in the serial bridge, unsafe firmware flashing, or unexpected motor actuation), report it privately first.

## What Is *In* Scope
- Issues in the Home Assistant add-on, Ingress Web UI, or MQTT bridge (e.g., injection, auth/exposure bugs, path traversal, secret leakage in logs).
- Issues in the bundled firmware that could cause unintended motor movement, unsafe RF behavior, or crashes.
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
Motorized skylights and blinds can cause injury or rain/water damage if operated unexpectedly. Treat any bug that could trigger unintended movement as high priority. See `DISCLAIMER.md` for full safety and legal notices.
