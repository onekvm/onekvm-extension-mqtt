#include "entity.hpp"
#include "discovery.hpp"
#include "userdata.hpp"
#include <mosquitto.h>
#if LIBMOSQUITTO_MAJOR < 2 || (LIBMOSQUITTO_MAJOR == 2 && LIBMOSQUITTO_MINOR < 1)
#include <mqtt_protocol.h>
#endif
#include <chrono>
#include <csignal>
#include <filesystem>
#include <future>
#include <iostream>
#include <optional>
#include <thread>
#include <sys/inotify.h>

namespace {
using namespace mqtt;
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t stopping = 0;
void stop(int) { stopping = 1; }
std::string runtime_path() { return env("ONEKVM_EXTENSION_SOCKET") + "/status.json"; }
void atomic_file(const std::string &path, const std::string &text) {
  std::ofstream output(path + ".tmp", std::ios::trunc);
  output << text;
  output.close();
  if (!output) throw std::runtime_error("Cannot write runtime state");
  std::filesystem::rename(path + ".tmp", path);
}
void check(int result) {
  if (result != MOSQ_ERR_SUCCESS) throw std::runtime_error(mosquitto_strerror(result));
}

class Service {
  struct DiscoveryBatch {
    DiscoveryTopics wanted;
    std::set<int> awaiting_ack;
    bool rejected = false;
  };

  Config config;
  mosquitto *client = nullptr;
  bool connected = false, rediscover = true, registry_known = false, power_known = false;
  bool power_available = false, power_led = false, disk_led = false;
  bool has_power_led = false, has_disk_led = false;
  std::map<std::string, Entity> contributed;
  std::map<std::string, std::string> states;
  DiscoveryTopics published;
  std::optional<DiscoveryBatch> batch;
  std::future<std::string> command;
  int watcher = -1;
  Clock::time_point last_state{}, last_reconnect{}, last_watch{}, discovery_retry{};
  std::string data_path;

  void status() const {
    JSON state(json_object_new_object());
    set(state.get(), "configured", !config.broker.empty());
    set(state.get(), "connected", connected);
    json_object_object_add(state.get(), "pid", json_object_new_int(getpid()));
    atomic_file(runtime_path(), dump(state.get()));
  }
  int publish(const std::string &name, const std::string &value, bool retained = true) {
    int id;
    check(mosquitto_publish(client, &id, name.c_str(), static_cast<int>(value.size()), value.data(), 1, retained));
    return id;
  }
  void changed_state(const std::string &name, const std::string &value) {
    if (!states.contains(name) || states[name] != value) {
      publish(name, value);
      states[name] = value;
    }
  }
  void subscribe(const std::string &name, bool control_command) {
    // MQTT 5 preserves the publisher's retain bit, including live retained
    // messages. Never replay a retained command when reconnecting.
    const int options = control_command ? MQTT_SUB_OPT_SEND_RETAIN_NEVER | MQTT_SUB_OPT_RETAIN_AS_PUBLISHED : 0;
    check(mosquitto_subscribe_v5(client, nullptr, name.c_str(), control_command ? 0 : 1, options, nullptr));
  }
  JSON discovery(const Entity &entity, const std::string &availability = {}) const {
    JSON value(json_object_new_object());
    set(value.get(), "name", entity.name);
    set(value.get(), "unique_id", config.device_id + "_" + entity.id);
    auto *device = json_object_new_object();
    auto *ids = json_object_new_array();
    json_object_array_add(ids, json_object_new_string(config.device_id.c_str()));
    json_object_object_add(device, "identifiers", ids);
    set(device, "name", "OneKVM " + config.device_id.substr(config.device_id.size() - 8));
    set(device, "manufacturer", "OneKVM");
    json_object_object_add(value.get(), "device", device);
    if (entity.id != "online") {
      auto *availability_list = json_object_new_array();
      for (const auto &name : {config.root() + "/availability", availability}) {
        if (name.empty()) continue;
        auto *entry = json_object_new_object();
        set(entry, "topic", name);
        json_object_array_add(availability_list, entry);
      }
      json_object_object_add(value.get(), "availability", availability_list);
      set(value.get(), "availability_mode", "all");
    }
    if (entity.component == "button") {
      set(value.get(), "command_topic", config.root() + "/command/" + entity.id);
      set(value.get(), "payload_press", "PRESS");
    } else {
      set(value.get(), "state_topic", entity.id == "online" ? config.root() + "/availability" : config.root() + "/state/" + entity.id);
      if (entity.component == "binary_sensor") {
        set(value.get(), "payload_on", entity.id == "online" ? "online" : "ON");
        set(value.get(), "payload_off", entity.id == "online" ? "offline" : "OFF");
      }
    }
    if (!entity.unit.empty()) set(value.get(), "unit_of_measurement", entity.unit);
    if (!entity.device_class.empty()) set(value.get(), "device_class", entity.device_class);
    return value;
  }
  void persist_discovery(const DiscoveryTopics &topics) {
    if (published == topics) return;
    write_userdata(data_path, save_discovery(topics));
    published = topics;
  }
  void discover() {
    std::map<std::string, std::string> publications;
    auto add = [&](const Entity &entity, const std::string &availability = "") {
      if (entity.component == "button") subscribe(config.root() + "/command/" + entity.id, true);
      if (!config.discovery) return;
      const std::string name = config.discovery_prefix + "/" + entity.component + "/" + config.device_id + "/" + entity.id + "/config";
      auto value = discovery(entity, availability);
      publications.emplace(name, dump(value.get()));
    };
    Entity online;
    online.id = "online"; online.component = "binary_sensor"; online.name = "Connection"; online.device_class = "connectivity";
    add(online);
    if (power_available) {
      if (has_power_led) { Entity entity; entity.id = "power"; entity.component = "binary_sensor"; entity.name = "Computer power"; entity.device_class = "power"; add(entity, config.root() + "/power/availability"); }
      if (has_disk_led) { Entity entity; entity.id = "disk"; entity.component = "binary_sensor"; entity.name = "Disk activity"; add(entity, config.root() + "/power/availability"); }
      if (config.power_control) {
        for (const auto &[id, name] : std::map<std::string, std::string>{{"power-short", "Power button"}, {"power-long", "Force power off"}, {"reset", "Reset button"}}) {
          Entity entity; entity.id = id; entity.component = "button"; entity.name = name;
          add(entity, config.root() + "/power/availability");
        }
      }
    }
    for (const auto &[id, entity] : contributed) add(entity, config.root() + "/extensions/availability");
    DiscoveryBatch next;
    auto journal = published;
    for (const auto &[name, value] : publications) {
      next.wanted.insert(name);
      journal.insert(name);
    }
    // Persist every topic before publishing it. Keep superseded topics until
    // the broker acknowledges their deletion, so a restart can retry it.
    persist_discovery(journal);
    // A failed probe is not an empty registry.
    if (!registry_known || !power_known) next.wanted = std::move(journal);
    for (const auto &[name, value] : publications) next.awaiting_ack.insert(publish(name, value));
    for (const auto &old : published) {
      if (next.wanted.contains(old)) continue;
      next.awaiting_ack.insert(publish(old, ""));
      const auto id = discovery_id(old, config);
      if (id.find("__") != std::string_view::npos) {
        const auto entity = contributed.find(std::string(id));
        if (entity == contributed.end() || entity->second.component == "button") {
          const auto state = config.root() + "/state/" + std::string(id);
          next.awaiting_ack.insert(publish(state, ""));
          states.erase(state);
        }
      }
    }
    batch = std::move(next);
    rediscover = false;
  }
  void reconcile_discovery() {
    if (Clock::now() < discovery_retry) return;
    try {
      if (batch) {
        if (!batch->awaiting_ack.empty()) return;
        if (batch->rejected) {
          batch.reset();
          rediscover = true;
          throw std::runtime_error("broker rejected a discovery publication");
        }
        persist_discovery(batch->wanted);
        batch.reset();
      }
      if (rediscover) discover();
    } catch (const std::exception &error) {
      std::cerr << "MQTT discovery update deferred: " << error.what() << '\n';
      discovery_retry = Clock::now() + std::chrono::seconds(5);
    }
  }
  void registry() {
    try {
      auto value = control("GET", "/api/extensions/points/extend.mqtt");
      auto updated = entities(value.get(), config);
      if (!registry_known || updated != contributed) {
        for (const auto &[id, old] : contributed) if (!updated.contains(id) || updated.at(id).component != old.component) {
          mosquitto_unsubscribe(client, nullptr, (config.root() + "/command/" + id).c_str());
          publish(config.root() + "/state/" + id, "");
          states.erase(config.root() + "/state/" + id);
        }
        contributed = std::move(updated); rediscover = true;
      }
      registry_known = true;
      changed_state(config.root() + "/extensions/availability", "online");
    } catch (const std::exception &) {
      registry_known = false;
      changed_state(config.root() + "/extensions/availability", "offline");
    }
  }
  void snapshot() {
    try {
      auto value = control("GET", "/api/power/status");
      const bool available = boolean(value.get(), "available");
      const bool power = get(value.get(), "pwr_led") != nullptr;
      const bool disk = get(value.get(), "hdd_led") != nullptr;
      if (!power_known || available != power_available || power != has_power_led || disk != has_disk_led) rediscover = true;
      power_known = true; power_available = available; has_power_led = power; has_disk_led = disk;
      changed_state(config.root() + "/power/availability", available ? "online" : "offline");
      if (available && power) { power_led = boolean(value.get(), "pwr_led"); changed_state(config.root() + "/state/power", power_led ? "ON" : "OFF"); }
      if (available && disk) { disk_led = boolean(value.get(), "hdd_led"); changed_state(config.root() + "/state/disk", disk_led ? "ON" : "OFF"); }
    } catch (const std::exception &) {
      power_known = false;
      changed_state(config.root() + "/power/availability", "offline");
    }
    bool entities_ready = registry_known;
    for (const auto &[id, entity] : contributed) {
      if (entity.component == "button") continue;
      try {
        auto request = invocation(entity);
        auto result = control("POST", "/api/extensions/points/extend.mqtt/invoke", request.get());
        auto *value = get(result.get(), entity.state_key.c_str());
        if (!value || json_object_is_type(value, json_type_object) || json_object_is_type(value, json_type_array)) throw std::runtime_error("Sensor state is unavailable");
        if (entity.component == "binary_sensor" && !json_object_is_type(value, json_type_boolean)) throw std::runtime_error("Binary sensor state must be boolean");
        changed_state(config.root() + "/state/" + id, entity.component == "binary_sensor" ? (json_object_get_boolean(value) ? "ON" : "OFF") : (json_object_is_type(value, json_type_string) ? json_object_get_string(value) : dump(value)));
      } catch (const std::exception &) { entities_ready = false; }
    }
    changed_state(config.root() + "/extensions/availability", entities_ready ? "online" : "offline");
  }
  void message(const mosquitto_message &message) {
    const std::string name(message.topic);
    const std::string payload(message.payloadlen ? static_cast<const char *>(message.payload) : "", static_cast<std::size_t>(message.payloadlen));
    if (name == config.discovery_prefix + "/status") {
      if (payload == "online") rediscover = true;
      return;
    }
    if (message.retain || payload != "PRESS") return;
    if (command.valid()) { publish(config.root() + "/result", "busy", false); return; }
    const auto prefix = config.root() + "/command/";
    if (!name.starts_with(prefix)) return;
    const auto id = name.substr(prefix.size());
    if (config.power_control && power_available && (id == "power-short" || id == "power-long" || id == "reset")) {
      command = std::async(std::launch::async, [id] {
        try { control("POST", "/api/power/action/" + id); return std::string("ok"); }
        catch (const std::exception &) { return std::string("failed"); }
      });
    } else if (const auto entity = contributed.find(id); entity != contributed.end() && entity->second.component == "button" && registry_known) {
      const Entity target = entity->second;
      command = std::async(std::launch::async, [target] {
        try { auto request = invocation(target); control("POST", "/api/extensions/points/extend.mqtt/invoke", request.get()); return std::string("ok"); }
        catch (const std::exception &) { return std::string("failed"); }
      });
    }
  }
  void watch() {
    if (watcher < 0 && Clock::now() - last_watch > std::chrono::seconds(5)) {
      last_watch = Clock::now();
      watcher = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
      if (watcher >= 0 && inotify_add_watch(watcher, env("ONEKVM_CONTRIBUTIONS_DIRECTORY", "/run/onekvm").c_str(), IN_CREATE | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF) < 0) { close(watcher); watcher = -1; }
      if (watcher >= 0 && connected) registry();
    }
    if (watcher < 0) return;
    alignas(inotify_event) std::array<char, 8192> events{};
    const auto count = read(watcher, events.data(), events.size());
    bool refresh = false;
    for (std::size_t offset = 0; count > 0 && offset + sizeof(inotify_event) <= static_cast<std::size_t>(count);) {
      auto *event = reinterpret_cast<const inotify_event *>(events.data() + offset);
      if (event->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF)) { close(watcher); watcher = -1; }
      refresh |= (event->mask & IN_Q_OVERFLOW) || (event->len && std::string_view(event->name) == "contributions-generation");
      offset += sizeof(inotify_event) + event->len;
    }
    if (refresh && connected) { registry(); rediscover = true; }
  }
public:
  explicit Service(Config settings) : config(std::move(settings)), data_path(env("ONEKVM_EXTENSION_DATA") + "/discovery.json") {
    try {
      published = load_discovery(read_file(data_path), config);
    } catch (const std::exception &) { }
    status();
  }
  ~Service() { if (watcher >= 0) close(watcher); if (client) mosquitto_destroy(client); }
  void run() {
    if (config.broker.empty()) { while (!stopping) std::this_thread::sleep_for(std::chrono::milliseconds(100)); return; }
    client = mosquitto_new(config.device_id.c_str(), true, this);
    if (!client) throw std::runtime_error("MQTT client allocation failed");
    check(mosquitto_int_option(client, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V5));
    if (!config.username.empty()) check(mosquitto_username_pw_set(client, config.username.c_str(), config.password.c_str()));
    if (config.tls) check(mosquitto_tls_set(client, config.ca_file.c_str(), nullptr, nullptr, nullptr, nullptr));
    check(mosquitto_will_set(client, (config.root() + "/availability").c_str(), 7, "offline", 1, true));
    mosquitto_connect_callback_set(client, [](mosquitto *, void *data, int reason) {
      auto &self = *static_cast<Service *>(data);
      try {
        self.connected = reason == 0;
        self.status();
        if (!self.connected) return;
        self.states.clear();
        self.registry_known = self.power_known = false;
        self.rediscover = true;
        self.subscribe(self.config.discovery_prefix + "/status", false);
        self.publish(self.config.root() + "/availability", "online");
        self.registry(); self.snapshot();
      } catch (const std::exception &) { std::cerr << "MQTT initialization failed\n"; }
    });
    mosquitto_disconnect_callback_set(client, [](mosquitto *, void *data, int) {
      auto &self = *static_cast<Service *>(data); self.connected = false;
      try { self.status(); } catch (const std::exception &) { }
    });
    mosquitto_message_callback_set(client, [](mosquitto *, void *data, const mosquitto_message *message) {
      try { if (message && message->payloadlen >= 0 && message->payloadlen <= 64) static_cast<Service *>(data)->message(*message); }
      catch (const std::exception &) { std::cerr << "MQTT command rejected\n"; }
    });
    mosquitto_publish_v5_callback_set(client, [](mosquitto *, void *data, int id, int reason, const mosquitto_property *) {
      auto &pending = static_cast<Service *>(data)->batch;
      if (pending && pending->awaiting_ack.erase(id) && reason >= 0x80) pending->rejected = true;
    });
    watch();
    bool started = false;
    while (!stopping) {
      if (!connected && Clock::now() - last_reconnect >= std::chrono::seconds(5)) {
        last_reconnect = Clock::now();
        const int result = started ? mosquitto_reconnect(client) : mosquitto_connect(client, config.broker.c_str(), config.port, 60);
        if (result == MOSQ_ERR_SUCCESS) started = true;
      }
      const int result = mosquitto_loop(client, 100, 1);
      if (result != MOSQ_ERR_SUCCESS) {
        if (connected) { connected = false; status(); }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      watch();
      if (!connected) continue;
      if (Clock::now() - last_state >= std::chrono::seconds(config.interval)) { last_state = Clock::now(); snapshot(); if (!registry_known) registry(); }
      reconcile_discovery();
      if (command.valid() && command.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        publish(config.root() + "/result", command.get(), false);
        snapshot();
      }
    }
    if (connected) {
      for (const auto &name : published) publish(name, "");
      publish(config.root() + "/availability", "offline");
      // Drain queued discovery removals and the final retained availability.
      const auto deadline = Clock::now() + std::chrono::seconds(2);
      while (Clock::now() < deadline && mosquitto_loop(client, 50, 1) == MOSQ_ERR_SUCCESS) { }
      mosquitto_disconnect(client);
      mosquitto_loop(client, 50, 1);
    }
    connected = false; status();
  }
};
}

int main(int argc, char **argv) {
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--status") { std::cout << mqtt::read_file(runtime_path()) << '\n'; return 0; }
    auto config = mqtt::load_config();
    if (argc == 2 && std::string_view(argv[1]) == "--check") return 0;
    if (argc == 2 && std::string_view(argv[1]) == "--health") {
      auto status = mqtt::parse(mqtt::read_file(runtime_path()));
      auto *value = mqtt::get(status.get(), "pid");
      const auto pid = value ? json_object_get_int64(value) : 0;
      return pid > 1 && pid <= INT32_MAX && kill(static_cast<pid_t>(pid), 0) == 0 ? 0 : 1;
    }
    if (argc != 1 || mqtt::env("ONEKVM_EXTENSION_ID") != "mqtt") throw std::runtime_error("Managed MQTT identity required");
    std::signal(SIGTERM, stop); std::signal(SIGINT, stop); std::signal(SIGPIPE, SIG_IGN);
    check(mosquitto_lib_init());
    { Service service(std::move(config)); service.run(); }
    mosquitto_lib_cleanup();
    return 0;
  } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
