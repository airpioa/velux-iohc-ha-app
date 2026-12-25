#!/usr/bin/env bash
# Fast repository validation & safety checks (no hardware required).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${REPO_ROOT}"

echo "=== 1. Python syntax checks ==="
python3 -m py_compile velux_iohc_mqtt/velux_mqtt_bridge.py
python3 -m py_compile velux_iohc_mqtt_experimental/velux_mqtt_bridge.py
echo "  [OK] Python bridge scripts compile cleanly"

echo "=== 2. Shell syntax checks ==="
bash -n velux_iohc_mqtt/run.sh
bash -n velux_iohc_mqtt_experimental/run.sh
for s in scripts/*.sh; do
  bash -n "${s}"
done
echo "  [OK] Shell scripts pass bash -n"

echo "=== 3. Add-on config.yaml validation ==="
python3 - <<'PY'
import pathlib, re, sys

addons = [
    pathlib.Path("velux_iohc_mqtt/config.yaml"),
    pathlib.Path("velux_iohc_mqtt_experimental/config.yaml"),
]
seen_slugs = set()
required = ("name:", "description:", "version:", "slug:", "arch:", "options:", "schema:")
for p in addons:
    text = p.read_text(encoding="utf-8")
    for key in required:
        if key not in text:
            sys.exit(f"ERROR: {p} missing required key {key}")
    m = re.search(r'^slug:\s*["\']?([^"\'\s]+)["\']?', text, re.M)
    if not m:
        sys.exit(f"ERROR: {p} missing valid slug")
    slug = m.group(1)
    if slug in seen_slugs:
        sys.exit(f"ERROR: duplicate slug '{slug}' in {p}")
    seen_slugs.add(slug)
    print(f"  [OK] {p} (slug={slug})")
PY

echo "=== 4. Bundled Intel HEX checks ==="
for h in velux_iohc_mqtt/firmware/velux.hex velux_iohc_mqtt_experimental/firmware/velux.hex; do
  if [ ! -s "${h}" ]; then
    echo "ERROR: ${h} is missing or empty" >&2
    exit 1
  fi
  bad_line="$(grep -v '^:' "${h}" | grep -v '^[[:space:]]*$' | head -n 1 || true)"
  if [ -n "${bad_line}" ]; then
    echo "ERROR: ${h} contains non-Intel-HEX line: ${bad_line}" >&2
    exit 1
  fi
  echo "  [OK] ${h} ($(wc -l < "${h}" | tr -d ' ') lines)"
done

echo "=== 5. AppArmor profile checks ==="
for addon in velux_iohc_mqtt velux_iohc_mqtt_experimental; do
  ap="${addon}/apparmor.txt"
  if [ ! -f "${ap}" ]; then
    echo "ERROR: missing ${ap}" >&2
    exit 1
  fi
  if ! grep -q "^profile ${addon} " "${ap}"; then
    echo "ERROR: ${ap} profile name must match '${addon}'" >&2
    exit 1
  fi
  if ! grep -qE '^\s*/init\s+rix,' "${ap}"; then
    echo "ERROR: ${ap} must grant '/init rix,' (read+exec required for #! shell script)" >&2
    exit 1
  fi
  if ! grep -qE '^\s*/run/\*\*\s+rwkix,' "${ap}"; then
    echo "ERROR: ${ap} must grant '/run/** rwkix,' (exec required for s6-overlay stage0)" >&2
    exit 1
  fi
  echo "  [OK] ${ap}"
done

echo "=== 6. Unit tests ==="
python3 -m unittest discover -s tests -v

echo "=== 7. Hygiene / secrets guard ==="
for forbidden in firmware/velux_secrets.h firmware/config/rail/slc_args.json firmware/cmake_gcc/build; do
  if [ -e "${forbidden}" ]; then
    echo "ERROR: forbidden file/dir present: ${forbidden}" >&2
    exit 1
  fi
done
echo "  [OK] No forbidden secrets or machine-specific firmware files found"

echo ""
echo "All checks passed!"
