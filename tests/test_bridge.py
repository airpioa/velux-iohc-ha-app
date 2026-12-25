"""Unit tests for Velux 2.4 GHz MQTT Bridge (no hardware required)."""

import importlib.util
import json
import pathlib
import sys
import threading
import types
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent


def _load_bridge_module(rel_path: str):
    """Import velux_mqtt_bridge.py with a lightweight stub for paho.mqtt.client."""
    if "paho" not in sys.modules:
        paho = types.ModuleType("paho")
        mqtt = types.ModuleType("paho.mqtt")
        client_mod = types.ModuleType("paho.mqtt.client")
        client_mod.CallbackAPIVersion = types.SimpleNamespace(VERSION1=1, VERSION2=2)
        client_mod.Client = object
        mqtt.client = client_mod
        paho.mqtt = mqtt
        sys.modules["paho"] = paho
        sys.modules["paho.mqtt"] = mqtt
        sys.modules["paho.mqtt.client"] = client_mod

    spec = importlib.util.spec_from_file_location("velux_mqtt_bridge", REPO_ROOT / rel_path)
    mod = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(mod)
    return mod


class FakeMqtt:
    def __init__(self):
        self.published = []
        self.subscribed = []

    def publish(self, topic, payload, retain=False):
        self.published.append((topic, payload, retain))

    def subscribe(self, topic):
        self.subscribed.append(topic)


def _make_bare_bridge(mod):
    b = object.__new__(mod.VeluxMqttBridge)
    b.devices = {}
    b.keys = {"transfer_key": "00" * 16, "key_2w": "11" * 16}
    b.mqtt_connected = True
    b.transfer_key_set = True
    b.key_2w_set = True
    b.pairing = False
    b.sniff_active = False
    b.sensor_data = {"die_temp_c": 29.5, "channel": 5}
    b.imu_ok = False
    b.state_lock = threading.Lock()
    b._settle_timers = {}
    b.client = FakeMqtt()
    return b


class BridgeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = _load_bridge_module("velux_iohc_mqtt/velux_mqtt_bridge.py")
        cls.mod_exp = _load_bridge_module("velux_iohc_mqtt_experimental/velux_mqtt_bridge.py")

    def test_slugify(self):
        self.assertEqual(self.mod.slugify("Kitchen Skylight!"), "kitchen_skylight")
        self.assertEqual(self.mod.slugify("   "), "device")

    def test_separate_mqtt_devices_with_via_device(self):
        b = _make_bare_bridge(self.mod)
        dev = {"id": "kitchen", "name": "Kitchen", "type": "skylight", "addr": "010203", "key": "aa" * 16}
        b.publish_cover_discovery(dev)
        cover_cfg = json.loads(next(p for t, p, _ in b.client.published if t.endswith("/cover/velux_kitchen/config")))
        pos_cfg = json.loads(next(p for t, p, _ in b.client.published if t.endswith("/sensor/velux_kitchen_position/config")))
        self.assertEqual(cover_cfg["device"]["identifiers"], ["xiao_mg24_velux_kitchen"])
        self.assertEqual(cover_cfg["device"]["via_device"], "xiao_mg24_velux_bridge")
        self.assertEqual(pos_cfg["device"]["identifiers"], ["xiao_mg24_velux_kitchen"])

    def test_diagnostics_redacts_secrets_and_addresses(self):
        b = _make_bare_bridge(self.mod)
        b.devices = {
            "skylight": {
                "id": "skylight",
                "type": "skylight",
                "addr": "abcdef",
                "addr_2w": "123456",
                "key": "ff" * 16,
                "seq": 42,
                "position": 50,
            }
        }
        diag = b.get_diagnostics()
        dumped = json.dumps(diag)
        self.assertNotIn("abcdef", dumped)
        self.assertNotIn("123456", dumped)
        self.assertNotIn("ff" * 16, dumped)
        self.assertNotIn("11" * 16, dumped)
        self.assertTrue(diag["transfer_key_set"])
        self.assertTrue(diag["devices"][0]["addr_2w_set"])

    def test_rolling_code_wrap_math(self):
        # Normal advance
        self.assertTrue(((10 - 9) & 0xFFFF) < 0x8000)
        # Wrap past 0xFFFF
        self.assertTrue(((2 - 0xFFFE) & 0xFFFF) < 0x8000)
        # Reject older replay
        self.assertFalse(((5 - 10) & 0xFFFF) < 0x8000)

    def test_publish_state_cancels_timer_on_final_state(self):
        b = _make_bare_bridge(self.mod)
        b.devices = {"s1": {"id": "s1", "addr_2w": "", "position": 100}}
        b.publish_state("s1", 100, "opening", settle_to_pos=100)
        self.assertIn("s1", b._settle_timers)
        b.publish_state("s1", 100)
        self.assertNotIn("s1", b._settle_timers)

    def test_beta_and_experimental_bridges_match(self):
        beta = (REPO_ROOT / "velux_iohc_mqtt/velux_mqtt_bridge.py").read_text(encoding="utf-8")
        exp = (REPO_ROOT / "velux_iohc_mqtt_experimental/velux_mqtt_bridge.py").read_text(encoding="utf-8")
        self.assertEqual(beta, exp)


if __name__ == "__main__":
    unittest.main()
