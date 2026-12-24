#!/usr/bin/env python3
"""Home Assistant OS add-on MQTT Auto-Discovery bridge for XIAO MG24 (standard & Sense)."""

import glob
import json
import os
import select
import termios
import threading
import time

import paho.mqtt.client as mqtt

MQTT_HOST = os.environ.get("MQTT_HOST", "core-mosquitto")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
MQTT_USER = os.environ.get("MQTT_USER", "")
MQTT_PASS = os.environ.get("MQTT_PASS", "")
DISCOVERY_PREFIX = os.environ.get("MQTT_DISCOVERY_PREFIX", "homeassistant")
BASE_TOPIC = os.environ.get("VELUX_MQTT_TOPIC", "velux")
AUTO_DISCOVER_PAIRED = os.environ.get("VELUX_AUTO_DISCOVER", "true").lower() in ("1", "true", "yes")

DEFAULT_DEVICES = [
    {"slot": "skylight", "name": "Skylight 1", "addr_2w": ""},
]

BRIDGE_DEVICE = {
    "identifiers": ["xiao_mg24_velux_bridge"],
    "name": "Velux 2.4 GHz Bridge (XIAO MG24)",
    "manufacturer": "Seeed Studio / Custom",
    "model": "XIAO MG24 io-homecontrol",
}


def load_devices():
    raw = os.environ.get("VELUX_DEVICES_JSON", "").strip()
    if raw:
        try:
            items = json.loads(raw)
            if isinstance(items, list) and items:
                return items
        except json.JSONDecodeError as exc:
            print(f"Invalid VELUX_DEVICES_JSON ({exc}); using defaults", flush=True)
    return DEFAULT_DEVICES


def find_serial_port():
    env_port = os.environ.get("VELUX_PORT", "").strip()
    if env_port:
        return env_port
    for pattern in (
        "/dev/serial/by-id/*XIAO_MG24*",
        "/dev/serial/by-id/*Seeed*",
        "/dev/ttyACM*",
        "/dev/cu.usbmodem*",
    ):
        matches = sorted(glob.glob(pattern))
        if matches:
            return matches[0]
    raise RuntimeError("No XIAO MG24 serial port found. Check USB passthrough or set serial_port.")


def open_serial(port):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = attrs[1] = attrs[3] = 0
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[4] = attrs[5] = termios.B115200
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 1
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


class VeluxMqttBridge:
    def __init__(self, port, devices):
        self.port = port
        self.fd = open_serial(port)
        self.devices = {d["slot"]: d for d in devices if d.get("slot")}
        self.addr_to_slot = {
            d["addr_2w"].lower(): d["slot"]
            for d in devices
            if d.get("slot") and d.get("addr_2w")
        }
        self.imu_discovered = False
        self.discovered_slots = set()
        self.serial_lock = threading.Lock()
        try:
            self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION1, client_id="xiao-mg24-velux")
        except AttributeError:
            self.client = mqtt.Client(client_id="xiao-mg24-velux")
        if MQTT_USER:
            self.client.username_pw_set(MQTT_USER, MQTT_PASS)
        self.client.will_set(f"{BASE_TOPIC}/bridge/status", "offline", retain=True)
        self.client.on_connect = self.on_connect
        self.client.on_message = self.on_message

    def send_cli(self, cmd):
        with self.serial_lock:
            os.write(self.fd, f"\r\n{cmd}\r\n".encode("ascii"))

    def publish_sensor_discovery(self, key, name, unit=None, device_class=None):
        topic = f"{DISCOVERY_PREFIX}/sensor/velux_{key}/config"
        payload = {
            "name": name,
            "unique_id": f"xiao_mg24_velux_{key}",
            "state_class": "measurement",
            "state_topic": f"{BASE_TOPIC}/bridge/{key}",
            "availability_topic": f"{BASE_TOPIC}/bridge/status",
            "device": BRIDGE_DEVICE,
        }
        if unit:
            payload["unit_of_measurement"] = unit
        if device_class:
            payload["device_class"] = device_class
        self.client.publish(topic, json.dumps(payload), retain=True)

    def publish_cover_discovery(self, slot, name=None):
        if not name:
            name = slot.replace("skylight", "Skylight ").replace("blind", "Blind").strip()
            if name == "Skylight":
                name = "Skylight 1"
        topic = f"{DISCOVERY_PREFIX}/cover/velux_{slot}/config"
        payload = {
            "name": name,
            "unique_id": f"xiao_mg24_velux_{slot}",
            "device_class": "window" if "blind" not in slot else "blind",
            "command_topic": f"{BASE_TOPIC}/{slot}/set",
            "position_topic": f"{BASE_TOPIC}/{slot}/position",
            "set_position_topic": f"{BASE_TOPIC}/{slot}/set_position",
            "state_topic": f"{BASE_TOPIC}/{slot}/state",
            "availability_topic": f"{BASE_TOPIC}/bridge/status",
            "payload_open": "OPEN",
            "payload_close": "CLOSE",
            "payload_stop": "STOP",
            "position_open": 100,
            "position_closed": 0,
            "optimistic": False,
            "device": BRIDGE_DEVICE,
        }
        self.client.publish(topic, json.dumps(payload), retain=True)
        self.client.subscribe(f"{BASE_TOPIC}/{slot}/set")
        self.client.subscribe(f"{BASE_TOPIC}/{slot}/set_position")
        self.discovered_slots.add(slot)
        print(f"Published discovery for '{name}' ({slot})", flush=True)

    def publish_discovery(self):
        for slot, dev in self.devices.items():
            self.publish_cover_discovery(slot, dev.get("name", slot))

        # Available on both standard XIAO MG24 and XIAO MG24 Sense
        self.publish_sensor_discovery("die_temp_c", "Board Temperature", "°C", "temperature")
        print("Published discovery for 'Board Temperature'", flush=True)

    def publish_imu_discovery_if_needed(self):
        if self.imu_discovered:
            return
        self.imu_discovered = True
        self.publish_sensor_discovery("imu_temp_c", "IMU Temperature", "°C", "temperature")
        self.publish_sensor_discovery("ax_mg", "IMU Accel X", "mg")
        self.publish_sensor_discovery("ay_mg", "IMU Accel Y", "mg")
        self.publish_sensor_discovery("az_mg", "IMU Accel Z", "mg")
        self.publish_sensor_discovery("gx_dps", "IMU Gyro X", "°/s")
        self.publish_sensor_discovery("gy_dps", "IMU Gyro Y", "°/s")
        self.publish_sensor_discovery("gz_dps", "IMU Gyro Z", "°/s")
        print("Published discovery for Sense IMU sensors", flush=True)

    def publish_state(self, slot, pos):
        pos = max(0, min(100, int(pos)))
        self.client.publish(f"{BASE_TOPIC}/{slot}/position", str(pos), retain=True)
        self.client.publish(f"{BASE_TOPIC}/{slot}/state", "open" if pos > 0 else "closed", retain=True)

    def on_connect(self, client, userdata, flags, rc):
        print(f"MQTT connected (rc={rc}) to {MQTT_HOST}:{MQTT_PORT}", flush=True)
        client.publish(f"{BASE_TOPIC}/bridge/status", "online", retain=True)
        self.publish_discovery()
        for slot in self.devices:
            client.subscribe(f"{BASE_TOPIC}/{slot}/set")
            client.subscribe(f"{BASE_TOPIC}/{slot}/set_position")
        self.send_cli("velux status")
        self.send_cli("velux sensors")

    def on_message(self, client, userdata, msg):
        parts = msg.topic.split("/")
        if len(parts) < 3 or parts[0] != BASE_TOPIC:
            return
        slot, action = parts[1], parts[2]
        if slot not in self.devices:
            return
        payload = msg.payload.decode("utf-8", errors="ignore").strip()
        if action == "set":
            cmd = payload.upper()
            if cmd == "OPEN":
                self.send_cli(f"velux {slot} open")
            elif cmd == "CLOSE":
                self.send_cli(f"velux {slot} close")
            elif cmd == "STOP":
                self.send_cli(f"velux {slot} stop")
        elif action == "set_position":
            try:
                pct = max(0, min(100, int(float(payload))))
                self.send_cli(f"velux {slot} pos {pct}")
            except ValueError:
                pass

    def serial_reader(self):
        buf = ""
        while True:
            r, _, _ = select.select([self.fd], [], [], 0.5)
            if not r:
                continue
            try:
                chunk = os.read(self.fd, 4096)
            except BlockingIOError:
                continue
            if not chunk:
                continue
            buf += chunk.decode("utf-8", errors="replace")
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                line = line.strip()
                if not line.startswith("{"):
                    continue
                try:
                    ev = json.loads(line)
                except json.JSONDecodeError:
                    continue
                etype = ev.get("event")
                if etype in ("velux_status", "velux_state", "velux_remote", "velux_boot", "velux_paired"):
                    slot = ev.get("device")
                    if slot and ev.get("paired") and slot not in self.discovered_slots and AUTO_DISCOVER_PAIRED:
                        self.devices[slot] = {"slot": slot}
                        self.publish_cover_discovery(slot)
                    if slot in self.devices and "position" in ev:
                        self.publish_state(slot, ev["position"])
                elif etype == "velux_2w_status":
                    src = str(ev.get("src", "")).lower()
                    slot = self.addr_to_slot.get(src)
                    if slot and "position" in ev:
                        self.publish_state(slot, ev["position"])
                elif etype == "velux_sensors":
                    if "die_temp_c" in ev:
                        self.client.publish(f"{BASE_TOPIC}/bridge/die_temp_c", str(ev["die_temp_c"]), retain=True)
                    if ev.get("imu_ok"):
                        self.publish_imu_discovery_if_needed()
                        mapping = {
                            "temp_c": "imu_temp_c",
                            "ax_mg": "ax_mg",
                            "ay_mg": "ay_mg",
                            "az_mg": "az_mg",
                            "gx_dps": "gx_dps",
                            "gy_dps": "gy_dps",
                            "gz_dps": "gz_dps",
                        }
                        for src_k, dst_k in mapping.items():
                            if src_k in ev:
                                self.client.publish(f"{BASE_TOPIC}/bridge/{dst_k}", str(ev[src_k]), retain=True)

    def run(self):
        threading.Thread(target=self.serial_reader, daemon=True).start()
        self.client.connect(MQTT_HOST, MQTT_PORT, keepalive=60)
        self.client.loop_forever()


if __name__ == "__main__":
    devices = load_devices()
    while True:
        try:
            port = find_serial_port()
            break
        except RuntimeError as exc:
            print(f"{exc} Retrying in 5s...", flush=True)
            time.sleep(5)
    print(f"Using XIAO MG24 serial port: {port}", flush=True)
    VeluxMqttBridge(port, devices).run()
