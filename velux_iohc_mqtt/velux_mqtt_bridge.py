#!/usr/bin/env python3
"""Home Assistant OS add-on MQTT Auto-Discovery bridge + Ingress Web UI for XIAO MG24."""

import collections
import glob
import http.server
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
TRANSFER_KEY = os.environ.get("VELUX_TRANSFER_KEY", "").strip()
WEB_PORT = int(os.environ.get("VELUX_WEB_PORT", "8099"))

DEFAULT_DEVICES = [
    {"slot": "skylight", "name": "Skylight 1", "addr_2w": ""},
]

ALL_SLOTS = ["blind", "skylight"] + [f"skylight{i}" for i in range(2, 16)]

BRIDGE_DEVICE = {
    "identifiers": ["xiao_mg24_velux_bridge"],
    "name": "Velux 2.4 GHz Bridge (XIAO MG24)",
    "manufacturer": "Seeed Studio / Custom",
    "model": "XIAO MG24 io-homecontrol",
}

INDEX_HTML = r"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>Velux 2.4 GHz Bridge</title>
  <style>
    :root { --bg:#0f1419; --card:#1a222c; --text:#e6edf3; --muted:#8b949e; --accent:#3b82f6; --ok:#22c55e; --warn:#f59e0b; --err:#ef4444; --border:#2b3644; }
    * { box-sizing: border-box; }
    body { margin:0; font-family: system-ui, -apple-system, sans-serif; background:var(--bg); color:var(--text); padding:20px; }
    .wrap { max-width:920px; margin:0 auto; }
    h1 { margin:0 0 6px; font-size:22px; }
    .sub { color:var(--muted); margin-bottom:18px; font-size:13px; }
    .grid { display:grid; grid-template-columns:repeat(auto-fit,minmax(260px,1fr)); gap:14px; margin-bottom:14px; }
    .card { background:var(--card); border:1px solid var(--border); border-radius:12px; padding:16px; margin-bottom:14px; }
    .card h2 { margin:0 0 12px; font-size:15px; color:#cbd5e1; }
    .badge { display:inline-block; padding:2px 8px; border-radius:999px; font-size:12px; font-weight:600; background:#263241; }
    .badge.ok { background:rgba(34,197,94,.2); color:var(--ok); }
    .badge.err { background:rgba(239,68,68,.2); color:var(--err); }
    .row { display:flex; gap:8px; flex-wrap:wrap; align-items:center; }
    input, select, button { font-size:14px; padding:8px 12px; border-radius:8px; border:1px solid var(--border); background:#0f1419; color:var(--text); }
    input[type=text], input[type=password] { flex:1; min-width:200px; }
    button { background:#253142; cursor:pointer; font-weight:600; }
    button:hover { background:#314157; }
    button.primary { background:var(--accent); border-color:var(--accent); color:#fff; }
    button.warn { background:rgba(245,158,11,.2); border-color:var(--warn); color:#fcd34d; }
    button.danger { background:rgba(239,68,68,.2); border-color:var(--err); color:#fca5a5; }
    .dev { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; padding:10px 0; border-top:1px solid var(--border); }
    .dev:first-of-type { border-top:none; }
    .meta { font-size:12px; color:var(--muted); }
    pre { margin:0; background:#0b0f14; border:1px solid var(--border); border-radius:8px; padding:10px; max-height:240px; overflow:auto; font-size:12px; color:#93c5fd; }
  </style>
</head>
<body>
<div class="wrap">
  <h1>Velux 2.4 GHz Bridge</h1>
  <div class="sub">Seeed Studio XIAO MG24 (Standard &amp; Sense) &middot; MQTT Auto-Discovery &amp; Pairing Console</div>

  <div class="grid">
    <div class="card">
      <h2>Status</h2>
      <div class="row" style="margin-bottom:8px;">
        <span id="mqttBadge" class="badge">MQTT: …</span>
        <span id="tkBadge" class="badge">Transfer Key: …</span>
        <span id="pairBadge" class="badge" style="display:none;">PAIRING ACTIVE</span>
      </div>
      <div class="meta" id="portInfo">Port: …</div>
      <div class="meta" id="tempInfo">Board Temp: …</div>
      <div class="row" style="margin-top:10px;">
        <button onclick="sendCmd('velux status')">Refresh Status</button>
        <button onclick="sendCmd('velux sensors')">Read Sensors</button>
        <button onclick="sendCmd('velux sniff on')">Sniff ON</button>
        <button onclick="sendCmd('velux sniff off')">Sniff OFF</button>
      </div>
    </div>

    <div class="card">
      <h2>1-Way Transfer Key</h2>
      <div class="meta" style="margin-bottom:8px;">One-time 32-hex key (stored in board Flash NVM). Also configurable in the add-on Configuration tab.</div>
      <div class="row">
        <input id="tkInput" type="password" placeholder="32 hex chars">
        <button class="primary" onclick="saveKey()">Save Key</button>
      </div>
    </div>
  </div>

  <div class="card">
    <h2>Pair New Skylight or Blind</h2>
    <div class="row" style="margin-bottom:8px;">
      <select id="slotSelect"></select>
      <button class="primary" onclick="pairTx(false)">Pair via KLR 200 / Motor (pair_tx)</button>
      <button class="warn" onclick="pairTx(true)">Pair New ID (pair_tx new)</button>
      <button onclick="pairClone()">Clone Remote (pair)</button>
      <button class="danger" onclick="sendCmd('velux stop_pair')">Stop Pairing</button>
    </div>
    <div class="meta">Put <strong>one</strong> device in pairing mode first: KLR 200 (<em>Menu &rarr; New product &rarr; Prepare one-way control</em>), or press rear PAIR on a KLI remote for Clone mode.</div>
  </div>

  <div class="card">
    <h2>Devices</h2>
    <div id="devicesList" class="meta">Waiting for board status…</div>
  </div>

  <div class="card">
    <h2>Live Board Events</h2>
    <pre id="logBox">Waiting for events…</pre>
  </div>
</div>
<script>
const slotSel = document.getElementById('slotSelect');
['blind','skylight',...Array.from({length:14},(_,i)=>'skylight'+(i+2))].forEach(s=>{
  const o=document.createElement('option'); o.value=s; o.textContent=s; if(s==='skylight') o.selected=true; slotSel.appendChild(o);
});
async function api(path, body) {
  const r = await fetch(path, body ? {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(body)} : {});
  return r.json();
}
async function sendCmd(cmd) { await api('api/cmd', {cmd}); setTimeout(refresh, 250); }
async function saveKey() {
  const k = document.getElementById('tkInput').value.trim();
  if (!k) return;
  await sendCmd('velux set_transfer_key ' + k);
  document.getElementById('tkInput').value = '';
}
async function pairTx(forceNew) {
  const s = slotSel.value;
  await sendCmd('velux pair_tx ' + s + (forceNew ? ' new' : ''));
}
async function pairClone() {
  await sendCmd('velux pair ' + slotSel.value);
}
async function setPos(slot, pct) {
  await sendCmd('velux ' + slot + ' pos ' + pct);
}
async function refresh() {
  try {
    const st = await api('api/state');
    const mb = document.getElementById('mqttBadge');
    mb.textContent = 'MQTT: ' + (st.mqtt_connected ? 'Connected' : 'Disconnected');
    mb.className = 'badge ' + (st.mqtt_connected ? 'ok' : 'err');
    const tk = document.getElementById('tkBadge');
    tk.textContent = 'Transfer Key: ' + (st.transfer_key_set ? 'Set' : 'Not Set');
    tk.className = 'badge ' + (st.transfer_key_set ? 'ok' : 'err');
    document.getElementById('pairBadge').style.display = st.pairing ? 'inline-block' : 'none';
    document.getElementById('portInfo').textContent = 'Port: ' + st.port;
    document.getElementById('tempInfo').textContent = 'Board Temp: ' + (st.die_temp_c !== null ? st.die_temp_c + ' °C' : '…') + (st.imu_ok ? ' · IMU: OK' : ' · IMU: N/A (Standard/No ACK)');
    const dl = document.getElementById('devicesList');
    const entries = Object.values(st.slots || {});
    if (!entries.length) {
      dl.textContent = 'No paired devices reported yet. Use Pairing above or click Refresh Status.';
    } else {
      dl.innerHTML = entries.map(d => `
        <div class="dev">
          <div>
            <strong>${d.name || d.slot}</strong> <span class="badge">${d.slot}</span>
            <div class="meta">Addr: ${d.addr || '000000'} &middot; Seq: ${d.seq ?? 0} &middot; Pos: ${d.position ?? 0}%</div>
          </div>
          <div class="row">
            <button onclick="sendCmd('velux ${d.slot} open')">Open</button>
            <button onclick="sendCmd('velux ${d.slot} stop')">Stop</button>
            <button onclick="sendCmd('velux ${d.slot} close')">Close</button>
            <input type="range" min="0" max="100" value="${d.position ?? 0}" onchange="setPos('${d.slot}', this.value)">
          </div>
        </div>`).join('');
    }
    document.getElementById('logBox').textContent = (st.logs || []).slice().reverse().join('\n') || 'No events yet.';
  } catch (e) {}
}
refresh();
setInterval(refresh, 2000);
</script>
</body>
</html>
"""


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
        self.slot_states = {}
        self.logs = collections.deque(maxlen=40)
        self.mqtt_connected = False
        self.transfer_key_set = False
        self.pairing = False
        self.die_temp_c = None
        self.imu_ok = False
        self.imu_discovered = False
        self.discovered_slots = set()
        self.serial_lock = threading.Lock()
        self.state_lock = threading.Lock()
        try:
            self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION1, client_id="xiao-mg24-velux")
        except AttributeError:
            self.client = mqtt.Client(client_id="xiao-mg24-velux")
        if MQTT_USER:
            self.client.username_pw_set(MQTT_USER, MQTT_PASS)
        self.client.will_set(f"{BASE_TOPIC}/bridge/status", "offline", retain=True)
        self.client.on_connect = self.on_connect
        self.client.on_disconnect = self.on_disconnect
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
        self.mqtt_connected = (rc == 0)
        print(f"MQTT connected (rc={rc}) to {MQTT_HOST}:{MQTT_PORT}", flush=True)
        client.publish(f"{BASE_TOPIC}/bridge/status", "online", retain=True)
        self.publish_discovery()
        for slot in self.devices:
            client.subscribe(f"{BASE_TOPIC}/{slot}/set")
            client.subscribe(f"{BASE_TOPIC}/{slot}/set_position")
        if TRANSFER_KEY and len(TRANSFER_KEY.replace(":", "").replace(" ", "")) == 32:
            print("Applying configured transfer_key to board...", flush=True)
            self.send_cli(f"velux set_transfer_key {TRANSFER_KEY}")
        self.send_cli("velux status")
        self.send_cli("velux sensors")

    def on_disconnect(self, client, userdata, rc):
        self.mqtt_connected = False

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

    def get_ui_state(self):
        with self.state_lock:
            return {
                "port": self.port,
                "mqtt_connected": self.mqtt_connected,
                "transfer_key_set": self.transfer_key_set,
                "pairing": self.pairing,
                "die_temp_c": self.die_temp_c,
                "imu_ok": self.imu_ok,
                "slots": dict(self.slot_states),
                "logs": list(self.logs),
            }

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
                with self.state_lock:
                    self.logs.append(f"[{time.strftime('%H:%M:%S')}] {line}")
                try:
                    ev = json.loads(line)
                except json.JSONDecodeError:
                    continue
                etype = ev.get("event")
                if "transfer_key_set" in ev:
                    self.transfer_key_set = bool(ev["transfer_key_set"])
                if etype == "velux_pairing_armed":
                    self.pairing = True
                elif etype in ("velux_pairing_stopped", "velux_paired"):
                    self.pairing = False
                if etype in ("velux_status", "velux_state", "velux_remote", "velux_boot", "velux_paired"):
                    slot = ev.get("device")
                    if slot and ev.get("paired") and slot not in self.discovered_slots and AUTO_DISCOVER_PAIRED:
                        self.devices[slot] = {"slot": slot}
                        self.publish_cover_discovery(slot)
                    if slot and (slot in self.devices or ev.get("paired")):
                        with self.state_lock:
                            self.slot_states[slot] = {
                                "slot": slot,
                                "name": self.devices.get(slot, {}).get("name") or slot,
                                "addr": ev.get("addr", ""),
                                "seq": ev.get("seq", 0),
                                "position": ev.get("position", 0),
                                "paired": bool(ev.get("paired")),
                            }
                    if slot in self.devices and "position" in ev:
                        self.publish_state(slot, ev["position"])
                elif etype == "velux_2w_status":
                    src = str(ev.get("src", "")).lower()
                    slot = self.addr_to_slot.get(src)
                    if slot and "position" in ev:
                        self.publish_state(slot, ev["position"])
                        with self.state_lock:
                            if slot in self.slot_states:
                                self.slot_states[slot]["position"] = ev["position"]
                elif etype == "velux_sensors":
                    if "die_temp_c" in ev:
                        self.die_temp_c = ev["die_temp_c"]
                        self.client.publish(f"{BASE_TOPIC}/bridge/die_temp_c", str(ev["die_temp_c"]), retain=True)
                    self.imu_ok = bool(ev.get("imu_ok"))
                    if self.imu_ok:
                        self.publish_imu_discovery_if_needed()
                        for src_k, dst_k in (
                            ("temp_c", "imu_temp_c"),
                            ("ax_mg", "ax_mg"),
                            ("ay_mg", "ay_mg"),
                            ("az_mg", "az_mg"),
                            ("gx_dps", "gx_dps"),
                            ("gy_dps", "gy_dps"),
                            ("gz_dps", "gz_dps"),
                        ):
                            if src_k in ev:
                                self.client.publish(f"{BASE_TOPIC}/bridge/{dst_k}", str(ev[src_k]), retain=True)

    def start_web_ui(self):
        bridge = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, fmt, *args):
                return

            def _json(self, code, data):
                raw = json.dumps(data).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            def do_GET(self):
                if self.path.endswith("api/state"):
                    self._json(200, bridge.get_ui_state())
                    return
                raw = INDEX_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            def do_POST(self):
                if not self.path.endswith("api/cmd"):
                    self._json(404, {"error": "not found"})
                    return
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length).decode("utf-8") or "{}")
                cmd = str(body.get("cmd", "")).strip()
                if not cmd.startswith("velux "):
                    self._json(400, {"error": "only velux commands allowed"})
                    return
                bridge.send_cli(cmd)
                self._json(200, {"ok": True, "cmd": cmd})

        server = http.server.ThreadingHTTPServer(("0.0.0.0", WEB_PORT), Handler)
        print(f"Web UI listening on http://0.0.0.0:{WEB_PORT}", flush=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()

    def run(self):
        threading.Thread(target=self.serial_reader, daemon=True).start()
        self.start_web_ui()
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
