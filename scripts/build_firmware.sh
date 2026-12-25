#!/usr/bin/env bash
# Apply required autogen patches, build velux.hex, and optionally copy it into an add-on channel.
#
# Usage:
#   ./scripts/build_firmware.sh [PROJECT_DIR] [--copy-to-experimental] [--copy-to-beta]
#
# PROJECT_DIR defaults to ${REPO_ROOT}/firmware (must contain autogen/ and cmake_gcc/).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PATCH_DIR="${REPO_ROOT}/firmware/autogen_patches"

PROJECT_DIR="${REPO_ROOT}/firmware"
COPY_EXP=0
COPY_BETA=0

for arg in "$@"; do
  case "${arg}" in
    --copy-to-experimental) COPY_EXP=1 ;;
    --copy-to-beta) COPY_BETA=1 ;;
    -h|--help)
      sed -n '2,8p' "$0"
      exit 0
      ;;
    *) PROJECT_DIR="${arg}" ;;
  esac
done

if [ ! -d "${PROJECT_DIR}/autogen" ] || [ ! -d "${PROJECT_DIR}/cmake_gcc" ]; then
  echo "ERROR: ${PROJECT_DIR} must contain autogen/ and cmake_gcc/." >&2
  echo "Generate them first with Simplicity Studio v6 or 'slc generate' using firmware/velux.slcp." >&2
  exit 1
fi

echo "=== Applying autogen patches ==="
cp "${PATCH_DIR}/rail_config.c" "${PROJECT_DIR}/autogen/rail_config.c"
cp "${PATCH_DIR}/sl_cli_command_table_velux.inc" "${PROJECT_DIR}/autogen/sl_cli_command_table_velux.inc"

echo "=== Building firmware in ${PROJECT_DIR}/cmake_gcc ==="
cd "${PROJECT_DIR}/cmake_gcc"
cmake --preset project
cmake --build build --target velux

HEX_PATH="${PROJECT_DIR}/cmake_gcc/build/velux.hex"
if [ ! -f "${HEX_PATH}" ]; then
  # Fall back to finding velux.hex under build/
  HEX_PATH="$(find "${PROJECT_DIR}/cmake_gcc/build" -maxdepth 3 -name 'velux.hex' | head -n 1 || true)"
fi

if [ -z "${HEX_PATH}" ] || [ ! -f "${HEX_PATH}" ]; then
  echo "ERROR: Build finished but velux.hex was not found under ${PROJECT_DIR}/cmake_gcc/build." >&2
  exit 1
fi

echo "=== Built ${HEX_PATH} ==="
ls -lh "${HEX_PATH}"
if command -v shasum >/dev/null 2>&1; then
  shasum -a 256 "${HEX_PATH}"
elif command -v sha256sum >/dev/null 2>&1; then
  sha256sum "${HEX_PATH}"
fi

if [ "${COPY_EXP}" -eq 1 ]; then
  cp "${HEX_PATH}" "${REPO_ROOT}/velux_iohc_mqtt_experimental/firmware/velux.hex"
  echo "Copied -> velux_iohc_mqtt_experimental/firmware/velux.hex"
fi

if [ "${COPY_BETA}" -eq 1 ]; then
  cp "${HEX_PATH}" "${REPO_ROOT}/velux_iohc_mqtt/firmware/velux.hex"
  echo "Copied -> velux_iohc_mqtt/firmware/velux.hex"
fi
