#!/usr/bin/with-contenv bashio
# shellcheck shell=bash

set -e

bashio::log.info "Starting Velux 2.4 GHz MQTT Bridge..."

# Optional built-in CMSIS-DAP firmware flasher (pyocd)
if bashio::config.true 'flash_firmware_on_start'; then
  bashio::log.info "Built-in flasher enabled: installing EFR32MG24 device pack (if needed)..."
  pyocd pack update || true
  pyocd pack install efr32mg24b220f1536im48
  bashio::log.info "Flashing /firmware/velux.hex to XIAO MG24 over CMSIS-DAP..."
  pyocd flash -t efr32mg24b220f1536im48 /firmware/velux.hex
  bashio::log.info "Firmware flash complete! Waiting 3s for USB serial re-enumeration..."
  sleep 3
  bashio::log.warning "Remember to set flash_firmware_on_start back to false after flashing."
fi

# MQTT configuration: custom config overrides Supervisor auto-discovery
CUSTOM_HOST="$(bashio::config 'mqtt_host')"
if [ -n "${CUSTOM_HOST}" ] && [ "${CUSTOM_HOST}" != "null" ]; then
  export MQTT_HOST="${CUSTOM_HOST}"
  export MQTT_PORT="$(bashio::config 'mqtt_port')"
  export MQTT_USER="$(bashio::config 'mqtt_user')"
  export MQTT_PASS="$(bashio::config 'mqtt_password')"
  bashio::log.info "Using custom MQTT broker at ${MQTT_HOST}:${MQTT_PORT} (user: ${MQTT_USER})"
elif bashio::services.available "mqtt"; then
  export MQTT_HOST="$(bashio::services mqtt 'host')"
  export MQTT_PORT="$(bashio::services mqtt 'port')"
  export MQTT_USER="$(bashio::services mqtt 'username')"
  export MQTT_PASS="$(bashio::services mqtt 'password')"
  bashio::log.info "Using Supervisor MQTT broker at ${MQTT_HOST}:${MQTT_PORT} (user: ${MQTT_USER})"
else
  bashio::log.error "No MQTT broker configured! Start the Mosquitto add-on or set mqtt_host in Configuration."
  exit 1
fi

export VELUX_PORT="$(bashio::config 'serial_port')"
export VELUX_TRANSFER_KEY="$(bashio::config 'transfer_key')"
export VELUX_2W_KEY="$(bashio::config 'key_2w')"
export VELUX_2W_SRC="$(bashio::config 'src_2w')"
export VELUX_AUTO_DISCOVER="$(bashio::config 'auto_discover_paired')"
export MQTT_DISCOVERY_PREFIX="$(bashio::config 'discovery_prefix')"
export VELUX_MQTT_TOPIC="$(bashio::config 'base_topic')"
export VELUX_DEVICES_JSON="$(jq -c '.devices' /data/options.json)"

exec python3 -u /velux_mqtt_bridge.py
