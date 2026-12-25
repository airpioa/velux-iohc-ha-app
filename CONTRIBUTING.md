# Contributing

Thanks for your interest in improving **Velux 2.4 GHz MQTT Bridge**! Community captures, bug reports, docs, and pull requests are welcome — especially from users with 2.4 GHz Velux hardware in **US, CA, AU, and NZ**.

> **Important:** This is an independent, clean-room interoperability project. Before opening an issue or pull request, please make sure you comply with [DISCLAIMER.md](DISCLAIMER.md) and **never commit personal keys, device addresses, or proprietary vendor firmware/dumps**.

---

## High-Priority Areas for Help

- **2.4 GHz KLR 200 "Copy control pad" captures (`0x31 → 0x3C → 0x32`):** Over-the-air 2-Way key transfer on 2.4 GHz is not yet verified. Sanitized captures (with your personal key/addresses redacted or labeled) are very helpful.
- **Smooth live travel `%` in Home Assistant:** Fixing cover state updates so intermediate `0x04` percentages stream smoothly while a skylight is opening/closing instead of jumping to `0%` / `100%`.
- **Multi-channel `0x03 → 0x04` polling:** Improving `velux 2w_poll` and background RX across `ch 0` (`2425 MHz`), `ch 5` (`2450 MHz`), and `ch 10` (`2475 MHz`).
- **`0x04` `moving` flag handling:** Handling status replies where `moving: true` is still reported at `100%`.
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

Use placeholders like `<6-hex-addr>` or `<32-hex-key>` in documentation and tests.

---

## Reporting Bugs

Please open a GitHub issue and include:

1. **Region & hardware:** Country, Velux model/remote (e.g., KLR 200, KLI 311), and board variant (`XIAO MG24` vs `XIAO MG24 Sense`).
2. **Add-on version:** Found in `velux_iohc_mqtt/config.yaml` or the Home Assistant Add-on page.
3. **Steps to reproduce** and what you expected to happen.
4. **Sanitized logs / events** from the **Velux Bridge** Web UI or `ha apps logs` (redact keys and personal addresses).
5. **Channel & RF details:** Which RX channel (`0`, `5`, or `10`), approximate distance, and antenna type (ceramic vs external U.FL).

---

## Submitting Pull Requests

### Repository Layout
```text
velux-iohc-ha-addon/
├── velux_iohc_mqtt/          # Home Assistant OS add-on (config.yaml, bridge, Web UI, bundled firmware)
├── docs/
│   ├── SETUP.md              # End-user setup & troubleshooting guide
│   └── PROTOCOL_24GHZ.md     # Clean-room 2.4 GHz io-homecontrol protocol notes
├── DISCLAIMER.md             # Legal, interoperability & safety notices
├── CONTRIBUTING.md           # This guide
└── README.md                 # Overview & installation
```

### PR Checklist
- Keep changes focused and minimal (one fix or feature per PR when possible).
- Update `docs/SETUP.md` or `docs/PROTOCOL_24GHZ.md` if you change behavior, CLI commands, or configuration options.
- If your PR changes the add-on in `velux_iohc_mqtt/`, note whether `version` in `velux_iohc_mqtt/config.yaml` should be bumped (maintainers can also bump it on merge).
- Confirm you have **not** committed `/homeassistant/velux/*`, keys, addresses, or personal test files.
- Keep RF changes within legal power limits for the target 2.4 GHz regions (US/CA/AU/NZ) and maintain safe behavior for motorized skylights.

---

## Code & Protocol Standards

- Clean-room interoperability only — document observed frame formats and behavior in your own words.
- Do not add copyrighted vendor code, extracted encryption keys, or instructions for bypassing hardware security.
- Preserve existing 1-Way compatibility and stateless `/homeassistant/velux/devices.json` storage.
- Fail safely: never trigger unexpected motor movement on boot, reconnect, or invalid serial data.

## License

By contributing, you agree that your contributions will be licensed under the repository's **Apache-2.0** license (and respect any existing third-party notices in `NOTICE`).
