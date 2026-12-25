#!/usr/bin/env python3
"""Home Assistant OS add-on MQTT Auto-Discovery bridge + Ingress Web UI.

Stores an unlimited number of skylights & blinds in /homeassistant/velux/devices.json
and uses the XIAO MG24's stateless `tx_raw` / `pair_tx_raw` commands (with seamless
auto-import from legacy on-board NVM slots).
"""

import collections
import glob
import http.server
import json
import os
import re
import secrets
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
KEY_2W = os.environ.get("VELUX_2W_KEY", "").strip()
SRC_2W = os.environ.get("VELUX_2W_SRC", "").strip()
WEB_PORT = int(os.environ.get("VELUX_WEB_PORT", "8099"))

DEFAULT_STORE = "/homeassistant/velux/devices.json"
if not os.path.isdir("/homeassistant") and os.path.isdir("/config"):
    DEFAULT_STORE = "/config/velux/devices.json"
DEVICES_FILE = os.environ.get("VELUX_DEVICES_FILE", DEFAULT_STORE)
KEYS_FILE = os.path.join(os.path.dirname(DEVICES_FILE), "keys.json")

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
    .wrap { max-width:980px; margin:0 auto; }
    h1 { margin:0 0 6px; font-size:22px; }
    .sub { color:var(--muted); margin-bottom:18px; font-size:13px; }
    .grid { display:grid; grid-template-columns:repeat(auto-fit,minmax(270px,1fr)); gap:14px; margin-bottom:14px; }
    .card { background:var(--card); border:1px solid var(--border); border-radius:12px; padding:16px; margin-bottom:14px; }
    .card h2 { margin:0 0 12px; font-size:15px; color:#cbd5e1; }
    .badge { display:inline-block; padding:2px 8px; border-radius:999px; font-size:12px; font-weight:600; background:#263241; }
    .badge.ok { background:rgba(34,197,94,.2); color:var(--ok); }
    .badge.err { background:rgba(239,68,68,.2); color:var(--err); }
    .row { display:flex; gap:8px; flex-wrap:wrap; align-items:center; }
    input, select, button { font-size:14px; padding:7px 11px; border-radius:8px; border:1px solid var(--border); background:#0f1419; color:var(--text); }
    input.namebox { width:190px; }
    input.addrbox { width:92px; }
    input[type=password] { flex:1; min-width:200px; }
    button { background:#253142; cursor:pointer; font-weight:600; }
    button:hover { background:#314157; }
    button.primary { background:var(--accent); border-color:var(--accent); color:#fff; }
    button.warn { background:rgba(245,158,11,.2); border-color:var(--warn); color:#fcd34d; }
    button.danger { background:rgba(239,68,68,.2); border-color:var(--err); color:#fca5a5; }
    .dev { display:flex; justify-content:space-between; align-items:center; flex-wrap:wrap; gap:10px; padding:12px 0; border-top:1px solid var(--border); }
    .dev:first-of-type { border-top:none; }
    .meta { font-size:12px; color:var(--muted); }
    pre { margin:0; background:#0b0f14; border:1px solid var(--border); border-radius:8px; padding:10px; max-height:240px; overflow:auto; font-size:12px; color:#93c5fd; }
  </style>
</head>
<body>
<div class="wrap">
  <h1>Velux 2.4 GHz Bridge</h1>
  <div class="sub">Unlimited devices stored in <code>/homeassistant/velux/devices.json</code> &middot; Stateless XIAO MG24 radio</div>

  <div class="grid">
    <div class="card">
      <h2>Status &amp; Sensors</h2>
      <div class="row" style="margin-bottom:8px;">
        <span id="mqttBadge" class="badge">MQTT: …</span>
        <span id="tkBadge" class="badge">1W Key: …</span>
        <span id="k2wBadge" class="badge">2W Key: …</span>
        <span id="pairBadge" class="badge" style="display:none;">PAIRING ACTIVE</span>
      </div>
      <div class="meta" id="portInfo">Port: …</div>
      <div class="meta" id="storeInfo">Storage: …</div>
      <div class="meta" id="tempInfo">Board Temp: …</div>
      <div class="meta" id="diagInfo"></div>
      <div class="meta" id="imuInfo"></div>
      <div class="row" style="margin-top:10px;">
        <button onclick="sendCmd('velux status')">Sync Board</button>
        <button onclick="sendCmd('velux sensors')">Read Sensors</button>
        <button onclick="sendCmd('velux ch 0')">Ch 0</button>
        <button onclick="sendCmd('velux ch 5')">Ch 5</button>
        <button onclick="sendCmd('velux ch 10')">Ch 10</button>
        <button onclick="sendCmd('velux sniff on')">Sniff ON</button>
        <button onclick="sendCmd('velux sniff off')">Sniff OFF</button>
        <button class="warn" onclick="sendCmd('velux scan on')">Scan ALL Ch</button>
        <button onclick="sendCmd('velux scan off')">Scan OFF</button>
      </div>
    </div>

    <div class="card">
      <h2>Keys (Stored Locally, Never in Git)</h2>
      <div class="meta" style="margin-bottom:6px;">1-Way Transfer Key (32 hex chars):</div>
      <div class="row" style="margin-bottom:10px;">
        <input id="tkInput" type="password" placeholder="32 hex chars">
        <button class="primary" onclick="saveKey()">Save 1W</button>
      </div>
      <div class="meta" style="margin-bottom:6px;">2-Way System Key (32 hex) + Optional Controller Addr (6 hex):</div>
      <div class="row" style="margin-bottom:8px;">
        <input id="k2wInput" type="password" placeholder="2-Way 32 hex key">
        <input id="src2wInput" class="addrbox" placeholder="Src 6 hex">
        <button class="primary" onclick="save2wKey()">Save 2W</button>
      </div>
      <div class="row" style="margin-bottom:6px;">
        <button class="warn" onclick="sendCmd('velux 2w_copy')">1. Copy Key from KLR 200 (Auto)</button>
        <button onclick="sendCmd('velux 2w_pair')">Listen Only (0x31)</button>
      </div>
      <div class="meta">Click <strong>1. Receive Copy</strong> first, then start <em>Copy control pad</em> on your KLR 200. Captured keys save automatically to <code>/homeassistant/velux/keys.json</code> and reload on every reboot.</div>
    </div>
  </div>

  <div class="card">
    <h2>Add New Skylight or Blind (Unlimited)</h2>
    <div class="row" style="margin-bottom:8px;">
      <input id="newName" class="namebox" placeholder="e.g. Kitchen Skylight">
      <select id="newType">
        <option value="skylight">Skylight</option>
        <option value="blind">Blind</option>
      </select>
      <button class="primary" onclick="addDevice(true)">Add &amp; Pair via KLR 200 / Motor</button>
      <button onclick="addDevice(false)">Add Only</button>
      <button class="warn" onclick="sendCmd('velux pair skylight')">Clone Remote (pair)</button>
      <button class="danger" onclick="sendCmd('velux stop_pair')">Stop Pairing</button>
    </div>
    <div class="meta">Generates a unique random address &amp; AES-128 key inside Home Assistant (<code>/homeassistant/velux/devices.json</code>). Put <strong>one</strong> motor in pairing mode before clicking <strong>Add &amp; Pair</strong>.</div>
  </div>

  <div class="card">
    <h2>Devices (<span id="devCount">0</span>)</h2>
    <div id="devicesList" class="meta">No devices yet.</div>
  </div>

  <div class="card">
    <h2>Live Board Events</h2>
    <pre id="logBox">Waiting for events…</pre>
  </div>
</div>
<script>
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
async function save2wKey() {
  const k = document.getElementById('k2wInput').value.trim();
  const s = document.getElementById('src2wInput').value.trim();
  if (!k) return;
  await sendCmd('velux set_2w_key ' + k + (s ? ' ' + s : ''));
  document.getElementById('k2wInput').value = '';
}
async function addDevice(pairNow) {
  const name = document.getElementById('newName').value.trim() || 'New Skylight';
  const type = document.getElementById('newType').value;
  await api('api/add', {name, type, pair_now: pairNow});
  document.getElementById('newName').value = '';
  setTimeout(refresh, 300);
}
async function saveDevice(id) {
  const nameEl = document.getElementById('name-' + id);
  const addrEl = document.getElementById('addr2w-' + id);
  const name = nameEl ? nameEl.value.trim() : '';
  const addr_2w = addrEl ? addrEl.value.trim().toLowerCase() : '';
  const res = await api('api/update', {id, name, addr_2w});
  if (addrEl) addrEl.blur();
  if (nameEl) nameEl.blur();
  if (res && res.ok) await refresh(true);
}
async function pairDevice(id) {
  await api('api/pair', {id});
  setTimeout(refresh, 300);
}
async function deleteDevice(id) {
  if (!confirm('Remove ' + id + ' from Home Assistant?')) return;
  await api('api/delete', {id});
  setTimeout(refresh, 250);
}
async function controlDevice(id, action, value) {
  await api('api/control', {id, action, value});
  setTimeout(refresh, 250);
}
async function refresh(force) {
  try {
    const st = await api('api/state');
    const mb = document.getElementById('mqttBadge');
    mb.textContent = 'MQTT: ' + (st.mqtt_connected ? 'Connected' : 'Disconnected');
    mb.className = 'badge ' + (st.mqtt_connected ? 'ok' : 'err');
    const tk = document.getElementById('tkBadge');
    tk.textContent = '1W Key: ' + (st.transfer_key_set ? 'Set' : 'Not Set');
    tk.className = 'badge ' + (st.transfer_key_set ? 'ok' : 'err');
    const k2 = document.getElementById('k2wBadge');
    k2.textContent = '2W Key: ' + (st.key_2w_set ? 'Set' : 'Not Set');
    k2.className = 'badge ' + (st.key_2w_set ? 'ok' : 'err');
    document.getElementById('pairBadge').style.display = st.pairing ? 'inline-block' : 'none';
    document.getElementById('portInfo').textContent = 'Port: ' + st.port;
    document.getElementById('storeInfo').textContent = 'Storage: ' + st.devices_file;
    document.getElementById('tempInfo').textContent = 'Board Temp: ' + (st.die_temp_c !== null ? st.die_temp_c + ' °C' : '…') + (st.imu_ok ? ' · IMU: OK' : ' · IMU: N/A');
    const sd = st.sensor_data || {};
    document.getElementById('diagInfo').textContent = `Uptime: ${sd.uptime_s ?? '…'}s · TX: ${sd.tx_count ?? 0} · RX CRC-OK: ${sd.rx_crc_ok ?? 0} · RSSI: ${sd.rssi_dbm ?? '…'} dBm · Ch: ${sd.channel ?? 0}`;
    const imu = st.imu_data || {};
    document.getElementById('imuInfo').textContent = st.imu_ok
      ? `IMU Temp: ${imu.temp_c ?? '…'} °C · Accel(mg): ${imu.ax_mg ?? 0}, ${imu.ay_mg ?? 0}, ${imu.az_mg ?? 0} · Gyro(°/s): ${imu.gx_dps ?? 0}, ${imu.gy_dps ?? 0}, ${imu.gz_dps ?? 0}`
      : '';
    if (!force && document.activeElement && (document.activeElement.classList.contains('namebox') || document.activeElement.classList.contains('addrbox'))) return;
    const entries = Object.values(st.devices || {});
    document.getElementById('devCount').textContent = entries.length;
    const dl = document.getElementById('devicesList');
    if (!entries.length) {
      dl.textContent = 'No devices yet. Use "Add New Skylight or Blind" above or click Sync Board.';
    } else {
      dl.innerHTML = entries.map(d => `
        <div class="dev">
          <div>
            <div class="row">
              <input class="namebox" id="name-${d.id}" value="${(d.name || d.id).replace(/"/g,'&quot;')}" placeholder="Name">
              <input class="addrbox" id="addr2w-${d.id}" value="${(d.addr_2w || '').replace(/"/g,'&quot;')}" placeholder="2W addr">
              <button onclick="saveDevice('${d.id}')">Save</button>
              <button class="warn" onclick="pairDevice('${d.id}')">Pair</button>
              ${d.addr_2w ? `<button onclick="sendCmd('velux 2w_poll ${d.addr_2w}')">2W Poll</button><button class="warn" onclick="sendCmd('velux 2w_ask_challenge ${d.addr_2w}')">2W 0x31</button>` : ''}
              <button class="danger" onclick="deleteDevice('${d.id}')">Del</button>
            </div>
            <div class="meta" style="margin-top:4px;">ID: ${d.id} &middot; ${d.type || 'skylight'} &middot; Addr: ${d.addr} &middot; Seq: ${d.seq ?? 1} &middot; Pos: ${d.position ?? 0}%</div>
          </div>
          <div class="row">
            <button onclick="controlDevice('${d.id}','open')">Open</button>
            <button onclick="controlDevice('${d.id}','stop')">Stop</button>
            <button onclick="controlDevice('${d.id}','close')">Close</button>
            <input type="range" min="0" max="100" value="${d.position ?? 0}" onchange="controlDevice('${d.id}','pos',this.value)">
          </div>
        </div>`).join('');
    }
    document.getElementById('logBox').textContent = (st.logs || []).slice().reverse().join('\n') || 'No events yet.';
  } catch (e) {}
}
refresh();
setInterval(refresh, 2500);
</script>
</body>
</html>
"""


def slugify(text):
    s = re.sub(r"[^a-z0-9]+", "_", (text or "").lower()).strip("_")
    return s or "device"


def load_keys():
    if os.path.exists(KEYS_FILE):
        try:
            with open(KEYS_FILE, "r", encoding="utf-8") as f:
                data = json.load(f)
                if isinstance(data, dict):
                    return data
        except Exception:
            pass
    return {}


def save_keys(data):
    parent = os.path.dirname(KEYS_FILE)
    if parent:
        os.makedirs(parent, exist_ok=True)
    tmp = KEYS_FILE + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    os.replace(tmp, KEYS_FILE)


def load_store():
    if os.path.exists(DEVICES_FILE):
        try:
            with open(DEVICES_FILE, "r", encoding="utf-8") as f:
                data = json.load(f)
                if isinstance(data, dict):
                    return data
        except Exception as exc:
            print(f"Failed loading {DEVICES_FILE}: {exc}", flush=True)
    return {}


def save_store(devices):
    parent = os.path.dirname(DEVICES_FILE)
    if parent:
        os.makedirs(parent, exist_ok=True)
    tmp = DEVICES_FILE + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(devices, f, indent=2)
    os.replace(tmp, DEVICES_FILE)


def load_cfg_hints():
    raw = os.environ.get("VELUX_DEVICES_JSON", "").strip()
    hints = {}
    if raw:
        try:
            items = json.loads(raw)
            if isinstance(items, list):
                for it in items:
                    if isinstance(it, dict) and it.get("slot"):
                        hints[it["slot"]] = it
        except json.JSONDecodeError:
            pass
    return hints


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
    def __init__(self, port):
        self.port = port
        self.fd = open_serial(port)
        self.cfg_hints = load_cfg_hints()
        self.devices = load_store()
        self.keys = load_keys()
        self.ignored_addrs = set(a.lower() for a in self.keys.get("ignored_addrs", []))
        self.logs = collections.deque(maxlen=120)
        self.mqtt_connected = False
        self.transfer_key_set = bool(self.keys.get("transfer_key"))
        self.key_2w_set = bool(self.keys.get("key_2w"))
        self.pairing = False
        self.sniff_active = False
        self._settle_timers = {}
        self.die_temp_c = None
        self.sensor_data = {}
        self.imu_ok = False
        self.imu_data = {}
        self.imu_discovered = False
        self.serial_lock = threading.Lock()
        self.state_lock = threading.Lock()
        try:
            self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="xiao-mg24-velux")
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

    def publish_cover_discovery(self, dev):
        did = dev["id"]
        name = dev.get("name") or did
        dtype = dev.get("type", "skylight")
        cover_device = {
            "identifiers": [f"xiao_mg24_velux_{did}"],
            "name": name,
            "manufacturer": "VELUX (via XIAO MG24)",
            "model": f"2.4 GHz io-homecontrol {'Blind' if dtype == 'blind' else 'Skylight'}",
            "via_device": "xiao_mg24_velux_bridge",
        }
        topic = f"{DISCOVERY_PREFIX}/cover/velux_{did}/config"
        payload = {
            "name": name,
            "unique_id": f"xiao_mg24_velux_{did}",
            "device_class": "blind" if dtype == "blind" else "window",
            "command_topic": f"{BASE_TOPIC}/{did}/set",
            "position_topic": f"{BASE_TOPIC}/{did}/position",
            "set_position_topic": f"{BASE_TOPIC}/{did}/set_position",
            "state_topic": f"{BASE_TOPIC}/{did}/state",
            "availability_topic": f"{BASE_TOPIC}/bridge/status",
            "payload_open": "OPEN",
            "payload_close": "CLOSE",
            "payload_stop": "STOP",
            "position_open": 100,
            "position_closed": 0,
            "optimistic": False,
            "device": cover_device,
        }
        self.client.publish(topic, json.dumps(payload), retain=True)
        # Also expose a standalone numeric % sensor that updates live while opening/closing
        pos_topic = f"{DISCOVERY_PREFIX}/sensor/velux_{did}_position/config"
        pos_payload = {
            "name": f"{name} Position",
            "unique_id": f"xiao_mg24_velux_{did}_position",
            "state_class": "measurement",
            "unit_of_measurement": "%",
            "state_topic": f"{BASE_TOPIC}/{did}/position",
            "availability_topic": f"{BASE_TOPIC}/bridge/status",
            "device": cover_device,
        }
        self.client.publish(pos_topic, json.dumps(pos_payload), retain=True)
        self.client.subscribe(f"{BASE_TOPIC}/{did}/set")
        self.client.subscribe(f"{BASE_TOPIC}/{did}/set_position")
        print(f"Published discovery for '{name}' ({did})", flush=True)

    def remove_cover_discovery(self, did):
        topic = f"{DISCOVERY_PREFIX}/cover/velux_{did}/config"
        self.client.publish(topic, "", retain=True)
        self.client.publish(f"{DISCOVERY_PREFIX}/sensor/velux_{did}_position/config", "", retain=True)

    def publish_discovery(self):
        for dev in list(self.devices.values()):
            self.publish_cover_discovery(dev)
        self.publish_sensor_discovery("die_temp_c", "Board Temperature", "°C", "temperature")
        self.publish_sensor_discovery("uptime_s", "Bridge Uptime", "s", "duration")
        self.publish_sensor_discovery("tx_count", "RF TX Count")
        self.publish_sensor_discovery("rx_crc_ok", "RF RX CRC-OK")
        self.publish_sensor_discovery("rssi_dbm", "RF RSSI", "dBm", "signal_strength")
        self.publish_sensor_discovery("channel", "RF RX Channel")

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

    def publish_state(self, did, pos, state_override=None, settle_to_pos=None):
        pos = max(0, min(100, int(pos)))
        self.client.publish(f"{BASE_TOPIC}/{did}/position", str(pos), retain=True)
        state = state_override or ("open" if pos > 0 else "closed")
        self.client.publish(f"{BASE_TOPIC}/{did}/state", state, retain=True)
        old_timer = self._settle_timers.pop(did, None)
        if old_timer:
            old_timer.cancel()
        if state in ("opening", "closing"):
            with self.state_lock:
                dev = self.devices.get(did) or {}
                has_2w = bool(dev.get("addr_2w", "").strip())
                target = int(settle_to_pos) if settle_to_pos is not None else int(dev.get("position", pos))
            delay = 35.0 if has_2w else 3.0
            def _settle(d=did, p=target):
                self._settle_timers.pop(d, None)
                self.publish_state(d, p)
            t = threading.Timer(delay, _settle)
            t.daemon = True
            self._settle_timers[did] = t
            t.start()

    def _gen_unique_addr(self):
        used = {d.get("addr", "").lower() for d in self.devices.values()}
        while True:
            b = bytearray(secrets.token_bytes(3))
            if b == b"\x00\x00\x00" or b == b"\xff\xff\xff":
                b[2] ^= 1
            h = b.hex()
            if h not in used:
                return h

    def add_device(self, name, dtype="skylight", pair_now=False):
        with self.state_lock:
            base_id = slugify(name)
            did = base_id
            n = 2
            while did in self.devices:
                did = f"{base_id}_{n}"
                n += 1
            dev = {
                "id": did,
                "name": name,
                "type": "blind" if dtype == "blind" else "skylight",
                "addr": self._gen_unique_addr(),
                "key": secrets.token_hex(16),
                "seq": 1,
                "position": 0,
                "addr_2w": "",
            }
            self.devices[did] = dev
            save_store(self.devices)
        self.publish_cover_discovery(dev)
        self.publish_state(did, 0)
        if pair_now:
            self.pair_device(did)
        return dev

    def update_device(self, did, name=None, addr_2w=None):
        with self.state_lock:
            dev = self.devices.get(did)
            if not dev:
                return None
            if name:
                dev["name"] = name.strip()
            if addr_2w is not None:
                dev["addr_2w"] = addr_2w.strip().lower()
            save_store(self.devices)
        self.publish_cover_discovery(dev)
        print(f"Updated {did}: name='{dev.get('name')}', addr_2w='{dev.get('addr_2w')}'", flush=True)
        return dev

    def delete_device(self, did):
        with self.state_lock:
            dev = self.devices.get(did)
            if not dev:
                return False
            addr = str(dev.get("addr", "")).lower()
            if addr:
                self.ignored_addrs.add(addr)
                self.keys["ignored_addrs"] = sorted(self.ignored_addrs)
                save_keys(self.keys)
            del self.devices[did]
            save_store(self.devices)
        self.remove_cover_discovery(did)
        return True

    def pair_device(self, did):
        with self.state_lock:
            dev = self.devices.get(did)
            if not dev:
                return False
            seq = int(dev.get("seq", 1))
            dev["seq"] = (seq + 1) & 0xFFFF
            save_store(self.devices)
            cmd = f"velux pair_tx_raw {dev.get('type', 'skylight')} {dev['addr']} {dev['key']} {seq}"
        self.send_cli(cmd)
        return True

    def control_device(self, did, action, value=None):
        with self.state_lock:
            dev = self.devices.get(did)
            if not dev:
                return False
            act = (action or "").lower()
            if act == "open":
                main0, new_pos = 0x00, 100
            elif act == "close":
                main0, new_pos = 0xC8, 0
            elif act == "stop":
                main0, new_pos = 0xD2, dev.get("position", 0)
            elif act in ("pos", "position"):
                pct = max(0, min(100, int(float(value if value is not None else 50))))
                main0, new_pos = 200 - pct * 2, pct
            else:
                return False
            seq = int(dev.get("seq", 1))
            dev["seq"] = (seq + 2) & 0xFFFF
            old_pos = int(dev.get("position", 0))
            dev["position"] = new_pos
            save_store(self.devices)
            cmd = f"velux tx_raw {dev.get('type', 'skylight')} {dev['addr']} {dev['key']} {seq} {main0}"
            addr_2w = dev.get("addr_2w", "").strip().lower()
        self.send_cli(cmd)
        if act == "open":
            self.publish_state(did, old_pos if addr_2w else new_pos, "opening", settle_to_pos=new_pos)
        elif act == "close":
            self.publish_state(did, old_pos if addr_2w else new_pos, "closing", settle_to_pos=new_pos)
        else:
            self.publish_state(did, new_pos)
        if addr_2w:
            src_2w = SRC_2W or self.keys.get("src_2w", "")
            def _poll_seq(dst=addr_2w, src=src_2w):
                for wait_s in (2, 4, 6, 8, 10):
                    time.sleep(wait_s)
                    if self.sniff_active:
                        return
                    self.send_cli(f"velux 2w_poll {dst}" + (f" {src}" if src else ""))
            threading.Thread(target=_poll_seq, daemon=True).start()
        return True

    def import_board_device(self, ev):
        slot = ev.get("device")
        addr = str(ev.get("addr", "")).lower()
        key = str(ev.get("key", "")).lower()
        if not slot or not addr or addr == "000000" or len(key) != 32:
            return
        with self.state_lock:
            if addr in self.ignored_addrs:
                return
            for existing in self.devices.values():
                if existing.get("addr", "").lower() == addr:
                    return
            hint = self.cfg_hints.get(slot, {})
            name = hint.get("name") or slot.replace("skylight", "Skylight ").replace("blind", "Blind").strip()
            if name == "Skylight":
                name = "Skylight 1"
            did = slot
            n = 2
            while did in self.devices:
                did = f"{slot}_{n}"
                n += 1
            dev = {
                "id": did,
                "name": name,
                "type": "blind" if slot == "blind" else "skylight",
                "addr": addr,
                "key": key,
                "seq": int(ev.get("seq", 1)),
                "position": int(ev.get("position", 0)),
                "addr_2w": str(hint.get("addr_2w", "")).lower(),
            }
            self.devices[did] = dev
            save_store(self.devices)
        self.publish_cover_discovery(dev)
        self.publish_state(did, dev["position"])
        print(f"Auto-imported '{name}' ({addr}) into {DEVICES_FILE}", flush=True)

    def on_connect(self, client, userdata, flags, reason_code, properties=None):
        ok = (reason_code == 0) if isinstance(reason_code, int) else (not reason_code.is_failure)
        self.mqtt_connected = ok
        print(f"MQTT connected (rc={reason_code}) to {MQTT_HOST}:{MQTT_PORT}", flush=True)
        client.publish(f"{BASE_TOPIC}/bridge/status", "online", retain=True)
        self.publish_discovery()
        tk = TRANSFER_KEY or self.keys.get("transfer_key", "")
        if tk and len(tk.replace(":", "").replace(" ", "")) == 32:
            self.send_cli(f"velux set_transfer_key {tk}")
        k2 = KEY_2W or self.keys.get("key_2w", "")
        s2 = SRC_2W or self.keys.get("src_2w", "")
        if k2 and len(k2.replace(":", "").replace(" ", "")) == 32:
            self.send_cli(f"velux set_2w_key {k2}" + (f" {s2}" if s2 else ""))
        self.send_cli("velux status")
        self.send_cli("velux sensors")

    def on_disconnect(self, client, userdata, disconnect_flags=None, reason_code=0, properties=None):
        self.mqtt_connected = False

    def get_diagnostics(self):
        """Return a sanitized, secret-free diagnostic bundle safe to share in bug reports."""
        with self.state_lock:
            devices_safe = [
                {
                    "id": d.get("id"),
                    "type": d.get("type", "skylight"),
                    "addr": "**REDACTED**",
                    "addr_2w_set": bool(d.get("addr_2w")),
                    "seq": d.get("seq", 1),
                    "position": d.get("position", 0),
                }
                for d in self.devices.values()
            ]
            return {
                "mqtt_connected": self.mqtt_connected,
                "transfer_key_set": self.transfer_key_set,
                "key_2w_set": self.key_2w_set,
                "pairing": self.pairing,
                "sniff_active": self.sniff_active,
                "sensor_data": dict(self.sensor_data),
                "imu_ok": self.imu_ok,
                "device_count": len(devices_safe),
                "devices": devices_safe,
            }

    def on_message(self, client, userdata, msg):
        parts = msg.topic.split("/")
        if len(parts) < 3 or parts[0] != BASE_TOPIC:
            return
        did, action = parts[1], parts[2]
        if did not in self.devices:
            return
        payload = msg.payload.decode("utf-8", errors="ignore").strip()
        if action == "set":
            self.control_device(did, payload.lower())
        elif action == "set_position":
            try:
                self.control_device(did, "pos", payload)
            except ValueError:
                pass

    def get_ui_state(self):
        with self.state_lock:
            safe_devs = {
                did: {k: v for k, v in d.items() if k != "key"}
                for did, d in self.devices.items()
            }
            return {
                "port": self.port,
                "devices_file": DEVICES_FILE,
                "mqtt_connected": self.mqtt_connected,
                "transfer_key_set": self.transfer_key_set,
                "key_2w_set": self.key_2w_set,
                "pairing": self.pairing,
                "die_temp_c": self.die_temp_c,
                "sensor_data": dict(self.sensor_data),
                "imu_ok": self.imu_ok,
                "imu_data": dict(self.imu_data),
                "devices": safe_devs,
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
                if not line:
                    continue
                is_json = line.startswith("{")
                if is_json or any(k in line for k in ("[HOP]", "[EXHAUSTIVE]", "PSDU:", "FIFO STREAM", "SUMMARY:", "[VELUX-TX]")):
                    with self.state_lock:
                        self.logs.append(f"[{time.strftime('%H:%M:%S')}] {line}")
                    if not is_json:
                        print(line, flush=True)
                if not is_json:
                    continue
                try:
                    ev = json.loads(line)
                except json.JSONDecodeError:
                    continue
                etype = ev.get("event")
                if "transfer_key_set" in ev:
                    self.transfer_key_set = bool(ev["transfer_key_set"])
                if etype == "velux_2w_copy_started":
                    self.sniff_active = True
                if etype == "velux_2w_key_captured" and ev.get("key"):
                    self.sniff_active = False
                    self.key_2w_set = True
                    self.keys["key_2w"] = ev["key"]
                    if ev.get("src"):
                        self.keys["src_2w"] = ev["src"]
                    try:
                        save_keys(self.keys)
                    except Exception as exc:
                        print(f"Failed saving {KEYS_FILE}: {exc}", flush=True)
                if etype == "velux_sniff" and "enabled" in ev:
                    self.sniff_active = bool(ev["enabled"])
                if etype == "velux_scan" and "enabled" in ev:
                    if ev["enabled"]:
                        self.sniff_active = True
                if etype == "velux_channel" and "channel" in ev:
                    ch_val = ev["channel"]
                    self.sensor_data["channel"] = ch_val
                    self.client.publish(f"{BASE_TOPIC}/bridge/channel", str(ch_val), retain=True)
                if etype == "velux_pairing_armed":
                    self.pairing = True
                elif etype in ("velux_pairing_stopped", "velux_paired"):
                    self.pairing = False
                if etype in ("velux_status", "velux_boot", "velux_paired") and ev.get("paired") and AUTO_DISCOVER_PAIRED:
                    self.import_board_device(ev)
                elif etype == "velux_1w_rx":
                    addr = str(ev.get("addr", "")).lower()
                    rx_seq = int(ev.get("seq", 0))
                    main0 = int(ev.get("main0", 0xD2))
                    if addr:
                        with self.state_lock:
                            for did, dev in self.devices.items():
                                if dev.get("addr", "").lower() == addr:
                                    changed = False
                                    cur_seq = int(dev.get("seq", 1))
                                    if ((rx_seq - cur_seq) & 0xFFFF) < 0x8000:
                                        dev["seq"] = (rx_seq + 1) & 0xFFFF
                                        changed = True
                                    if main0 <= 0xC8:
                                        old_pos = int(dev.get("position", 0))
                                        new_pos = int(ev.get("position", old_pos))
                                        dev["position"] = new_pos
                                        changed = True
                                        st_ov = "opening" if new_pos > old_pos else ("closing" if new_pos < old_pos else None)
                                        self.publish_state(did, new_pos, st_ov)
                                    if changed:
                                        save_store(self.devices)
                                    break
                elif etype == "velux_2w_cmd_seen":
                    dst = str(ev.get("dst", "")).lower()
                    main0 = int(ev.get("main0", 0xD2))
                    if dst and main0 <= 0xC8:
                        with self.state_lock:
                            for did, dev in self.devices.items():
                                if dev.get("addr_2w", "").lower() == dst:
                                    old_pos = int(dev.get("position", 0))
                                    new_pos = int(ev.get("position", old_pos))
                                    st_ov = "opening" if new_pos > old_pos else ("closing" if new_pos < old_pos else None)
                                    self.publish_state(did, old_pos, st_ov)
                                    break
                elif etype == "velux_2w_status":
                    src = str(ev.get("src", "")).lower()
                    dst = str(ev.get("dst", "")).lower()
                    if src and dst:
                        with self.state_lock:
                            seen = set(a.lower() for a in self.keys.get("seen_2w_addrs", []))
                            if src not in seen or dst not in seen:
                                seen.add(src)
                                seen.add(dst)
                                self.keys["seen_2w_addrs"] = sorted(seen)
                                if not self.keys.get("src_2w"):
                                    self.keys["src_2w"] = src
                                try:
                                    save_keys(self.keys)
                                except Exception:
                                    pass
                    if "position" in ev:
                        new_pos = int(ev["position"])
                        moving = bool(ev.get("moving", False))
                        with self.state_lock:
                            for did, dev in self.devices.items():
                                a2 = dev.get("addr_2w", "").lower()
                                if a2 and (a2 == src or a2 == dst):
                                    old_pos = int(dev.get("position", new_pos))
                                    dev["position"] = new_pos
                                    dev["moving"] = moving
                                    save_store(self.devices)
                                    st_override = None
                                    if new_pos >= 100:
                                        st_override = "open"
                                    elif new_pos <= 0:
                                        st_override = "closed"
                                    elif moving:
                                        if new_pos > old_pos:
                                            st_override = "opening"
                                        elif new_pos < old_pos:
                                            st_override = "closing"
                                    self.publish_state(did, new_pos, st_override)
                                    break
                elif etype == "velux_sensors":
                    self.sensor_data = {
                        k: ev[k]
                        for k in ("die_temp_c", "uptime_s", "tx_count", "rx_crc_ok", "rssi_dbm", "channel")
                        if k in ev
                    }
                    for k, v in self.sensor_data.items():
                        if k == "die_temp_c":
                            self.die_temp_c = v
                        self.client.publish(f"{BASE_TOPIC}/bridge/{k}", str(v), retain=True)
                    self.imu_ok = bool(ev.get("imu_ok"))
                    if self.imu_ok:
                        self.imu_data = {
                            k: ev[k]
                            for k in ("temp_c", "ax_mg", "ay_mg", "az_mg", "gx_dps", "gy_dps", "gz_dps")
                            if k in ev
                        }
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
                if self.path.endswith("api/diagnostics"):
                    self._json(200, bridge.get_diagnostics())
                    return
                raw = INDEX_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length).decode("utf-8") or "{}")
                if self.path.endswith("api/add"):
                    dev = bridge.add_device(
                        str(body.get("name", "New Skylight")),
                        str(body.get("type", "skylight")),
                        bool(body.get("pair_now", False)),
                    )
                    self._json(200, {"ok": True, "id": dev["id"]})
                    return
                if self.path.endswith("api/update"):
                    dev = bridge.update_device(
                        str(body.get("id", "")),
                        body.get("name"),
                        body.get("addr_2w"),
                    )
                    self._json(200 if dev else 404, {"ok": bool(dev)})
                    return
                if self.path.endswith("api/pair"):
                    ok = bridge.pair_device(str(body.get("id", "")))
                    self._json(200 if ok else 404, {"ok": ok})
                    return
                if self.path.endswith("api/delete"):
                    ok = bridge.delete_device(str(body.get("id", "")))
                    self._json(200 if ok else 404, {"ok": ok})
                    return
                if self.path.endswith("api/control"):
                    ok = bridge.control_device(
                        str(body.get("id", "")),
                        str(body.get("action", "")),
                        body.get("value"),
                    )
                    self._json(200 if ok else 400, {"ok": ok})
                    return
                if self.path.endswith("api/cmd"):
                    cmd = str(body.get("cmd", "")).strip()
                    if not cmd.startswith("velux "):
                        self._json(400, {"error": "only velux commands allowed"})
                        return
                    parts = cmd.split()
                    if len(parts) >= 2 and parts[1] in ("2w_copy", "2w_pair"):
                        bridge.sniff_active = True
                    if len(parts) >= 3 and parts[1] == "sniff":
                        bridge.sniff_active = (parts[2].lower() == "on")
                    if len(parts) >= 3 and parts[1] == "scan" and parts[2].lower() == "on":
                        bridge.sniff_active = True
                    if len(parts) >= 3 and parts[1] == "set_transfer_key":
                        bridge.keys["transfer_key"] = parts[2]
                        save_keys(bridge.keys)
                    elif len(parts) >= 3 and parts[1] == "set_2w_key":
                        bridge.keys["key_2w"] = parts[2]
                        if len(parts) >= 4:
                            bridge.keys["src_2w"] = parts[3]
                        save_keys(bridge.keys)
                        bridge.key_2w_set = True
                    bridge.send_cli(cmd)
                    self._json(200, {"ok": True, "cmd": cmd})
                    return
                self._json(404, {"error": "not found"})

        server = http.server.ThreadingHTTPServer(("0.0.0.0", WEB_PORT), Handler)
        print(f"Web UI listening on http://0.0.0.0:{WEB_PORT}", flush=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()

    def run(self):
        threading.Thread(target=self.serial_reader, daemon=True).start()
        self.start_web_ui()
        # Auto-poll devices that have addr_2w set (every 30s)
        threading.Thread(target=self.auto_poll_loop, daemon=True).start()
        self.client.connect(MQTT_HOST, MQTT_PORT, keepalive=60)
        self.client.loop_forever()

    def auto_poll_loop(self):
        time.sleep(8)
        while True:
            if self.sniff_active:
                time.sleep(2.0)
                continue
            src_2w = SRC_2W or self.keys.get("src_2w", "")
            with self.state_lock:
                targets = [
                    (d.get("addr_2w", "").strip().lower(), src_2w)
                    for d in self.devices.values()
                    if d.get("addr_2w", "").strip()
                ]
            for dst, src in targets:
                if dst:
                    self.send_cli(f"velux 2w_poll {dst}" + (f" {src}" if src else ""))
                    time.sleep(1.0)
            time.sleep(30.0)


if __name__ == "__main__":
    while True:
        try:
            port = find_serial_port()
            break
        except RuntimeError as exc:
            print(f"{exc} Retrying in 5s...", flush=True)
            time.sleep(5)
    print(f"Using XIAO MG24 serial port: {port}", flush=True)
    VeluxMqttBridge(port).run()
