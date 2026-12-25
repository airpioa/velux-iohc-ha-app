# Contributing

Thanks for your interest in improving **Velux 2.4 GHz MQTT Bridge**! Community captures, bug reports, docs, and pull requests are welcome — especially from users with 2.4 GHz Velux hardware in **US, CA, AU, and NZ**.

> **Important:** This is an independent, clean-room interoperability project. Before opening an issue or pull request, please comply with [DISCLAIMER.md](DISCLAIMER.md) and **never commit personal keys, device addresses, or proprietary vendor firmware/dumps**.

---

## High-Priority Areas for Help

- **2.4 GHz 2-Way key transfer (`velux 2w_copy` / `0x32`):** Completing automatic decryption/capture of the 16-byte 2-Way System Key from a KLR 200 without needing a second control pad.
- **Faster live passive updates:** Improving multi-channel RX coverage across `Ch 0` (`2425 MHz`), `Ch 5` (`2450 MHz`), and `Ch 10` (`2475 MHz`).
- **XIAO MG24 Sense IMU (`LSM6DS3TR-C`):** Confirming working I2C pins/power sequencing on the Sense variant.
- **Compatibility reports:** Testing additional 2.4 GHz Velux skylights, blinds, or controllers.

---

## Never Commit Secrets or Personal Data

Before pushing a branch or posting logs/screenshots, **strip or replace**:

- Any 32-hex **1-Way transfer key** or **2-Way System Key**
- Personal 32-hex **device keys** from `/homeassistant/velux/devices.json`
- Your personal 6-hex **motor/controller addresses** (`addr`, `addr_2w`, `src_2w`)
- Home Assistant **MQTT credentials**, hostnames, or tokens
- Proprietary firmware dumps or extracted hardware secrets

Tip: the Web UI exposes a secret-free **`GET /api/diagnostics`** JSON endpoint safe to share in bug reports.

---

## Repository Layout

```text
velux-iohc-ha-app/
├── velux_iohc_mqtt/              # Beta channel (8/8 rating, AppArmor, s6-rc.d, bundled velux.hex)
├── velux_iohc_mqtt_experimental/ # Experimental channel for testing 2-Way / RF fixes
├── firmware/                     # Clean EFR32MG24 Simplicity SDK 2026.12.0 source & patches
├── scripts/                      # setup_firmware.sh, build_firmware.sh, test.sh
├── tests/                        # Unit tests (no hardware required)
├── docs/
│   ├── SETUP.md                  # End-user setup & troubleshooting guide
│   └── PROTOCOL_24GHZ.md         # Clean-room 2.4 GHz io-homecontrol protocol notes
├── SECURITY.md                   # Private vulnerability reporting & scope
├── DISCLAIMER.md                 # Legal, interoperability & safety notices
└── CONTRIBUTING.md               # This guide
```

---

## Prebuilt `velux.hex` Policy

- **Do not modify `*/firmware/velux.hex` in pull requests.** Submit source changes under `firmware/` only — CI automatically fails PRs that touch prebuilt binaries, and `.github/CODEOWNERS` requires maintainer review.
- **Never commit** `build/` folders, `autogen/`, `simplicity_sdk_2026.12.0/`, `velux_secrets.h`, or `config/rail/slc_args.json`.
- Maintainers rebuild and promote `velux.hex` to `velux_iohc_mqtt_experimental/` first, then `velux_iohc_mqtt/` after live hardware testing.

---

## Running Checks Locally

```bash
bash scripts/test.sh
```

`scripts/test.sh` validates:
1. Python syntax (`py_compile`)
2. Shell syntax (`bash -n`)
3. Both `config.yaml` files (required keys + unique slugs)
4. Both bundled `velux.hex` Intel HEX files
5. Both `apparmor.txt` profiles (matching slug, `/init rix,`, `/run/** rwkix,`)
6. Unit tests (`tests/test_bridge.py`)
7. Secrets / forbidden-file hygiene guard

GitHub Actions CI (`.github/workflows/ci.yml`) also runs `ruff` linting and Docker container build smoke tests for both add-on channels.

---

## Submitting Pull Requests

- Target the `main` branch; keep changes focused and minimal.
- Update `docs/SETUP.md`, `docs/PROTOCOL_24GHZ.md`, and the relevant `CHANGELOG.md` when changing behavior, CLI commands, or config options.
- If modifying `velux_iohc_mqtt/` or `velux_iohc_mqtt_experimental/`, keep `apparmor.txt` and `s6-rc.d` working and note whether `version` in `config.yaml` should be bumped.
- Test firmware changes safely — never trigger unexpected motor movement on boot, reconnect, or invalid serial data.

## License

By contributing, you agree that your contributions will be licensed under the repository's **Apache-2.0** license (and respect any existing third-party notices in `NOTICE`).
