"""Exercise a real broker with an isolated Core control socket.

MQTT_TEST_BINARY, MQTT_TEST_BROKER, MQTT_TEST_PUB and MQTT_TEST_SUB select
native executables. No device or running system service is used by this test.
"""
import http.server
import json
import os
from pathlib import Path
import queue
import signal
import socket
import socketserver
import subprocess
import tempfile
import threading
import time
import unittest


class UnixHTTP(socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
    daemon_threads = True


class Integration(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="mqtt-test-")
        self.root = Path(self.temp.name)
        self.addCleanup(self.temp.cleanup)
        self.actions = []
        self.invocations = []
        self.registry_failed = False
        self.entries = [
            {"point": "extend.mqtt", "id": "example/wake", "source": "example", "version": 1,
             "generation": 7, "method": "wake", "data": {"component": "button", "name": "Wake", "arguments": {"device": "lab"}}},
            {"point": "extend.mqtt", "id": "example/temperature", "source": "example", "version": 1,
             "generation": 7, "method": "status", "data": {"component": "sensor", "name": "Temperature", "state_key": "temperature", "unit_of_measurement": "°C"}},
            {"point": "extend.mqtt", "id": "denied/wake", "source": "denied", "version": 1,
             "generation": 7, "method": "wake", "data": {"component": "button", "name": "Denied"}},
        ]
        test = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def answer(self, value, status=200):
                body = json.dumps(value).encode()
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                if self.headers.get("X-OneKVM-Extension") != "mqtt":
                    return self.answer({}, 403)
                if self.path == "/api/power/status":
                    return self.answer({"available": True, "pwr_led": True, "hdd_led": False})
                if self.path == "/api/extensions/points/extend.mqtt":
                    return self.answer(test.entries, 503 if test.registry_failed else 200)
                self.answer({}, 404)

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
                if self.path.startswith("/api/power/action/"):
                    test.actions.append(self.path.rsplit("/", 1)[1])
                    return self.answer({})
                value = json.loads(body)
                if not any(entry["id"] == value["id"] and entry["generation"] == value["generation"] for entry in test.entries):
                    return self.answer({}, 409)
                test.invocations.append(value)
                self.answer({"temperature": 42})

        self.server = UnixHTTP(str(self.root / "control.sock"), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        config = self.root / "broker.conf"
        config.write_text(f"listener {self.port} 127.0.0.1\nallow_anonymous true\npersistence false\n")
        self.broker = subprocess.Popen([os.environ.get("MQTT_TEST_BROKER", "mosquitto"), "-c", str(config)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end, self.broker)
        self.wait(lambda: self.tcp_ready())
        self.messages = []
        self.events = queue.Queue()
        self.observer = subprocess.Popen([os.environ.get("MQTT_TEST_SUB", "mosquitto_sub"), "-h", "127.0.0.1", "-p", str(self.port), "-V", "mqttv5", "-t", "#", "-F", "%t\t%p"], stdout=subprocess.PIPE, text=True)
        self.addCleanup(self.end, self.observer)

        def collect():
            for line in self.observer.stdout:
                self.events.put(tuple(line.rstrip("\n").split("\t", 1)))

        threading.Thread(target=collect, daemon=True).start()
        for name in ["config", "data", "sockets", "generation"]:
            (self.root / name).mkdir()
        (self.root / "machine-id").write_text("test107\n")
        self.device = "onekvm-test107"
        self.topic = "onekvm/" + self.device
        self.config = {"broker": "127.0.0.1", "broker_port": self.port, "state_interval": 2, "allowed_plugins": "example"}
        self.write_config()
        self.environment = dict(os.environ, ONEKVM_EXTENSION_ID="mqtt", ONEKVM_EXTENSION_CONFIG=str(self.root / "config"), ONEKVM_EXTENSION_DATA=str(self.root / "data"), ONEKVM_EXTENSION_SOCKET=str(self.root / "sockets"), ONEKVM_CONTROL_SOCKET=str(self.root / "control.sock"), ONEKVM_MACHINE_ID_FILE=str(self.root / "machine-id"), ONEKVM_CONTRIBUTIONS_DIRECTORY=str(self.root / "generation"))
        self.binary = os.environ.get("MQTT_TEST_BINARY", str(Path(__file__).resolve().parents[1] / "build/onekvm-mqtt"))
        self.service = None

    @staticmethod
    def end(process):
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if process.stdout:
            process.stdout.close()

    def write_config(self):
        (self.root / "config/config.json").write_text(json.dumps(self.config))

    def tcp_ready(self):
        try:
            with socket.create_connection(("127.0.0.1", self.port), timeout=.1):
                return True
        except OSError:
            return False

    def wait(self, predicate, timeout=12):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            while not self.events.empty() if hasattr(self, "events") else False:
                self.messages.append(self.events.get_nowait())
            if predicate():
                return
            time.sleep(.03)
        self.fail(f"Timed out; messages={getattr(self, 'messages', [])[-12:]}")

    def pub(self, suffix, payload="PRESS", retained=False, absolute=False):
        command = [os.environ.get("MQTT_TEST_PUB", "mosquitto_pub"), "-h", "127.0.0.1", "-p", str(self.port), "-V", "mqttv5", "-t", suffix if absolute else self.topic + "/" + suffix, "-m", payload, "-q", "1"]
        if retained:
            command.append("-r")
        subprocess.run(command, check=True, timeout=3)

    def start(self):
        self.service = subprocess.Popen([self.binary], env=self.environment, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        self.addCleanup(self.end, self.service)
        self.wait(lambda: (self.topic + "/availability", "online") in self.messages)
        self.assertIsNone(self.service.poll())

    def notify(self):
        path = self.root / "generation/contributions-generation"
        path.with_suffix(".tmp").write_text(str(time.time_ns()))
        path.with_suffix(".tmp").replace(path)

    def test_discovery_commands_revocation_and_shutdown(self):
        self.pub("command/reset", retained=True)
        self.start()
        config_topic = f"homeassistant/button/{self.device}/power-short/config"
        self.wait(lambda: any(topic == config_topic and payload for topic, payload in self.messages))
        self.wait(lambda: (self.topic + "/power/availability", "online") in self.messages)
        self.wait(lambda: (self.topic + "/state/power", "ON") in self.messages)
        self.wait(lambda: (self.topic + "/state/example__temperature", "42") in self.messages)
        self.assertEqual(self.actions, [])
        self.assertFalse(any("denied__" in topic for topic, _ in self.messages))
        self.assertEqual(subprocess.run([self.binary, "--health"], env=self.environment).returncode, 0)
        self.pub("command/power-short", retained=True)
        time.sleep(.25)
        self.assertEqual(self.actions, [])
        self.pub("command/power-short")
        self.wait(lambda: self.actions == ["power-short"])
        self.wait(lambda: (self.topic + "/result", "ok") in self.messages)
        self.pub("command/example__wake")
        self.wait(lambda: any(item["id"] == "example/wake" for item in self.invocations))
        self.assertEqual(next(item for item in self.invocations if item["id"] == "example/wake")["arguments"], {"device": "lab"})
        previous = sum(topic == config_topic for topic, _ in self.messages)
        self.pub("homeassistant/status", "online", absolute=True)
        self.wait(lambda: sum(topic == config_topic for topic, _ in self.messages) > previous)
        wake_topic = f"homeassistant/button/{self.device}/example__wake/config"
        self.registry_failed = True
        self.notify()
        self.wait(lambda: (self.topic + "/extensions/availability", "offline") in self.messages)
        self.assertNotIn((wake_topic, ""), self.messages)
        self.entries = []
        self.registry_failed = False
        self.notify()
        self.wait(lambda: (wake_topic, "") in self.messages)
        calls = len(self.invocations)
        self.pub("command/example__wake")
        time.sleep(.2)
        self.assertEqual(len(self.invocations), calls)
        self.end(self.service)
        self.wait(lambda: (self.topic + "/availability", "offline") in self.messages)
        self.assertIn((config_topic, ""), self.messages)

    def test_tls_certificate_and_hostname_verification(self):
        self.end(self.observer)
        self.end(self.broker)
        key, cert = self.root / "broker.key", self.root / "broker.crt"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=wrong-host.invalid", "-addext", "subjectAltName=IP:127.0.0.1", "-keyout", str(key), "-out", str(cert)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        config = self.root / "tls-broker.conf"
        config.write_text(f"listener {self.port} 127.0.0.1\nallow_anonymous true\npersistence false\ncertfile {cert}\nkeyfile {key}\n")
        self.broker = subprocess.Popen([os.environ.get("MQTT_TEST_BROKER", "mosquitto"), "-c", str(config)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end, self.broker)
        self.wait(lambda: self.tcp_ready())
        self.config.update(tls=True, ca_file=str(cert))
        self.write_config()
        service = subprocess.Popen([self.binary], env=self.environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end, service)
        status = self.root / "sockets/status.json"
        self.wait(lambda: status.exists() and json.loads(status.read_text())["connected"])
        self.end(service)
        # The same trusted certificate must fail on a hostname not in its SAN.
        self.config["broker"] = "localhost"
        self.write_config()
        service = subprocess.Popen([self.binary], env=self.environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end, service)
        time.sleep(.8)
        self.assertFalse(json.loads(status.read_text())["connected"])

    def test_last_will_and_configuration_validation(self):
        self.start()
        self.service.send_signal(signal.SIGKILL)
        self.service.wait(timeout=3)
        self.wait(lambda: (self.topic + "/availability", "offline") in self.messages)
        self.assertNotEqual(subprocess.run([self.binary, "--health"], env=self.environment).returncode, 0)
        self.config["topic_prefix"] = "onekvm/#"
        self.write_config()
        self.assertNotEqual(subprocess.run([self.binary, "--check"], env=self.environment, stderr=subprocess.DEVNULL).returncode, 0)


if __name__ == "__main__":
    unittest.main()
