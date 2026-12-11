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
import stat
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
        self.lease_denied = False
        self.lease_attempts = 0
        self.lease_completions = 0
        self.mount_data = lambda _: None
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

        class UserdataHandler(socketserver.BaseRequestHandler):
            def handle(self):
                if self.request.recv(1) != b"W":
                    return
                test.lease_attempts += 1
                if test.lease_denied:
                    return self.request.sendall(b"denied\n")
                test.mount_data("rw")
                try:
                    self.request.sendall(b"ok\n")
                    if self.request.recv(1) != b"":
                        return
                finally:
                    test.mount_data("ro")
                test.lease_completions += 1
                self.request.sendall(b"ok\n")

        writer = UnixHTTP(str(self.root / "writer.sock"), UserdataHandler)
        threading.Thread(target=writer.serve_forever, daemon=True).start()
        self.addCleanup(writer.server_close)
        self.addCleanup(writer.shutdown)

        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.broker_config = self.root / "broker.conf"
        self.broker_config.write_text(f"listener {self.port} 127.0.0.1\nallow_anonymous true\npersistence true\npersistence_location {self.root}/\n")
        self.messages = []
        self.events = queue.Queue()
        self.start_broker()
        self.observe()
        for name in ["config", "data", "sockets", "generation"]:
            (self.root / name).mkdir()
        (self.root / "machine-id").write_text("testdevice\n")
        self.device = "onekvm-testdevice"
        self.topic = "onekvm/" + self.device
        self.config = {"broker": "127.0.0.1", "broker_port": self.port, "state_interval": 2, "allowed_plugins": "example"}
        self.write_config()
        self.environment = dict(os.environ, ONEKVM_EXTENSION_ID="mqtt", ONEKVM_EXTENSION_CONFIG=str(self.root / "config"), ONEKVM_EXTENSION_DATA=str(self.root / "data"), ONEKVM_EXTENSION_SOCKET=str(self.root / "sockets"), ONEKVM_CONTROL_SOCKET=str(self.root / "control.sock"), ONEKVM_MACHINE_ID_FILE=str(self.root / "machine-id"), ONEKVM_CONTRIBUTIONS_DIRECTORY=str(self.root / "generation"), ONEKVM_EXTENSION_USERDATA_WRITE_SOCKET=str(self.root / "writer.sock"))
        self.binary = os.environ.get("MQTT_TEST_BINARY", str(Path(__file__).resolve().parents[1] / "build/onekvm-mqtt"))
        self.service = None

    def start_broker(self):
        config = self.root / "broker-running.conf"
        config.write_text(self.broker_config.read_text())
        self.broker = subprocess.Popen([os.environ.get("MQTT_TEST_BROKER", "mosquitto"), "-c", str(config)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end, self.broker)
        self.wait(self.tcp_ready)

    def observe(self):
        observer = subprocess.Popen([os.environ.get("MQTT_TEST_SUB", "mosquitto_sub"), "-h", "127.0.0.1", "-p", str(self.port), "-V", "mqttv5", "-t", "#", "-F", "%t\t%p"], stdout=subprocess.PIPE, text=True)
        self.observer = observer
        self.addCleanup(self.end, observer)

        def collect():
            for line in observer.stdout:
                self.events.put(tuple(line.rstrip("\n").split("\t", 1)))

        threading.Thread(target=collect, daemon=True).start()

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
        if process.stderr:
            process.stderr.close()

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

    def test_discovery_ledger_retry_reconnect_and_restart(self):
        data = self.root / "data"
        ledger = data / "discovery.json"
        legacy = f"old/homeassistant/sensor/{self.device}/example__legacy/config"
        ledger.write_text(json.dumps([legacy]))
        self.pub(legacy, "legacy", retained=True, absolute=True)
        parent_namespace = os.environ.get("MQTT_TEST_PARENT_MNT_NS")
        if parent_namespace:
            self.assertNotEqual(os.readlink("/proc/self/ns/mnt"), parent_namespace)
            subprocess.run(["mount", "--bind", data, data], check=True)
            self.addCleanup(subprocess.run, ["umount", data], check=True)

            def remount(mode):
                subprocess.run(["mount", "-o", f"remount,bind,{mode}", data], check=True)

            self.mount_data = remount
            remount("ro")

        old = f"homeassistant/sensor/{self.device}/example__temperature/config"
        new = f"homeassistant/sensor/{self.device}/example__updated/config"
        status = self.root / "sockets/status.json"
        self.start()
        self.wait(lambda: (legacy, "") in self.messages and old in self.ledger_topics(ledger) and legacy not in self.ledger_topics(ledger))
        self.assertEqual(stat.S_IMODE(ledger.stat().st_mode), 0o600)
        # The renamed file is visible before the writer processes lease close.
        self.wait(lambda: self.lease_completions >= 2)
        self.assertEqual(self.lease_completions, 2)
        previous = ledger.stat()
        self.messages.clear()
        self.notify()
        self.pub("homeassistant/status", "online", absolute=True)
        self.wait(lambda: any(topic == old and payload for topic, payload in self.messages))
        self.assertEqual(self.lease_completions, 2)
        self.assertEqual(ledger.stat().st_ino, previous.st_ino)

        self.lease_denied = True
        updated = dict(self.entries[1], id="example/updated")
        self.entries = [updated]
        self.messages.clear()
        self.notify()
        self.wait(lambda: self.lease_attempts == 3)
        self.assertTrue(json.loads(status.read_text())["connected"])
        self.assertIsNone(self.service.poll())
        self.assertIn(old, self.ledger_topics(ledger))
        self.assertFalse(any(topic == new for topic, _ in self.messages))
        self.lease_denied = False
        self.wait(lambda: (old, "") in self.messages and new in self.ledger_topics(ledger) and old not in self.ledger_topics(ledger))
        self.assertTrue(any(topic == new and payload for topic, payload in self.messages))
        self.assertIn((self.topic + "/state/example__temperature", ""), self.messages)
        self.assertTrue(json.loads(status.read_text())["connected"])

        # The broker persists retained topics across a clean broker shutdown.
        # Change the contributors while disconnected and revoke on reconnect.
        self.end(self.broker)
        self.wait(lambda: not json.loads(status.read_text())["connected"])
        self.entries = []
        self.notify()
        self.messages.clear()
        self.start_broker()
        self.wait(lambda: json.loads(status.read_text())["connected"] and new not in self.ledger_topics(ledger))
        self.assert_retained_absent(new)
        self.assert_retained_absent(self.topic + "/state/example__updated")

        # Abruptly terminate MQTT with an entity on the broker, then revoke
        # using only the persisted ledger after restarting the process.
        self.entries = [updated]
        self.notify()
        self.wait(lambda: new in self.ledger_topics(ledger), timeout=15)
        self.assert_retained_present(new)
        self.service.kill()
        self.service.wait(timeout=5)
        self.entries = []
        self.messages.clear()
        self.start()
        self.wait(lambda: new not in self.ledger_topics(ledger))
        self.assert_retained_absent(new)
        self.assert_retained_absent(self.topic + "/state/example__updated")
        self.assertIsNone(self.service.poll())
        if parent_namespace:
            options = [line.split()[5] for line in Path("/proc/self/mountinfo").read_text().splitlines() if line.split()[4] == str(data)]
            self.assertEqual(len(options), 1)
            self.assertIn("ro", options[0].split(","))
        print(f"discovery: {self.lease_attempts} write requests, {self.lease_completions} completed, legacy ledger migrated, retained revocations verified")

    @staticmethod
    def ledger_topics(path):
        return json.loads(path.read_text()) if path.exists() else []

    def retained(self, topic):
        return subprocess.run([os.environ.get("MQTT_TEST_SUB", "mosquitto_sub"), "-h", "127.0.0.1", "-p", str(self.port), "-V", "mqttv5", "-t", topic, "-F", "%p", "-C", "1", "-W", "1"], capture_output=True, text=True, timeout=3)

    def assert_retained_absent(self, topic):
        result = self.retained(topic)
        self.assertEqual(result.returncode, 27, (topic, result.stdout, result.stderr))

    def assert_retained_present(self, topic):
        result = self.retained(topic)
        self.assertEqual(result.returncode, 0, (topic, result.stdout, result.stderr))
        self.assertTrue(result.stdout.strip())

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
