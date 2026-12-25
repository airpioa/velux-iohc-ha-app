#!/usr/bin/env bash
# Check and prepare prerequisites for building & flashing the EFR32MG24 firmware.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FW_DIR="${REPO_ROOT}/firmware"
PATCH_DIR="${FW_DIR}/autogen_patches"

echo "=== Velux 2.4 GHz Firmware Setup Check ==="
missing=0
for tool in python3 cmake arm-none-eabi-gcc; do
  if command -v "${tool}" >/dev/null 2>&1; then
    echo "  [OK] ${tool}: $(command -v "${tool}")"
  else
    echo "  [MISSING] ${tool}"
    missing=1
  fi
done

if command -v slc >/dev/null 2>&1; then
  echo "  [OK] slc: $(command -v slc)"
else
  echo "  [INFO] slc not on PATH (required only when regenerating autogen/ from velux.slcp)"
fi

if command -v pyocd >/dev/null 2>&1; then
  echo "  [OK] pyocd: $(command -v pyocd)"
else
  echo "  [INFO] pyocd not installed (install with: pip3 install pyocd)"
fi

echo ""
echo "=== Checking required autogen patches ==="
for f in rail_config.c sl_cli_command_table_velux.inc; do
  if [ -f "${PATCH_DIR}/${f}" ]; then
    echo "  [OK] firmware/autogen_patches/${f}"
  else
    echo "  [MISSING] firmware/autogen_patches/${f}"
    missing=1
  fi
done

echo ""
if [ "${1:-}" = "--install-pack" ]; then
  if command -v pyocd >/dev/null 2>&1; then
    echo "Installing pyocd EFR32MG24 device pack..."
    pyocd pack update || true
    pyocd pack install efr32mg24b220f1536im48
  else
    echo "ERROR: pyocd not found. Install it first: pip3 install pyocd" >&2
    exit 1
  fi
fi

if [ "${missing}" -ne 0 ]; then
  echo "Some build tools are missing. Install Simplicity Studio v6 / Simplicity SDK 2026.12.0,"
  echo "CMake, and arm-none-eabi-gcc, then re-run this script."
  exit 1
fi

echo "Environment looks ready!"
echo "Next steps:"
echo "  1. Generate project files from firmware/velux.slcp using Simplicity Studio v6 or 'slc generate'."
echo "  2. Run ./scripts/build_firmware.sh /path/to/generated-velux-project"
echo "  3. Add --copy-to-experimental to update velux_iohc_mqtt_experimental/firmware/velux.hex"
