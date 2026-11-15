#pragma once
#include "control.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>

namespace mqtt {
inline std::string read_file(const std::string &path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error("Cannot read runtime file");
  std::string result;
  std::array<char, 4096> buffer{};
  while (input.read(buffer.data(), buffer.size()) || input.gcount()) {
    result.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
    if (result.size() > (1U << 20)) throw std::runtime_error("Runtime file exceeds 1 MiB");
  }
  return result;
}
inline bool identifier(const std::string &value) {
  return !value.empty() && value.size() <= 63 && std::isalnum(static_cast<unsigned char>(value[0])) &&
    std::all_of(value.begin(), value.end(), [](unsigned char c) { return (c >= 'a' && c <= 'z') || std::isdigit(c) || c == '-'; });
}
inline bool topic(const std::string &value) {
  return !value.empty() && value.size() <= 128 && value.front() != '/' && value.back() != '/' &&
    std::all_of(value.begin(), value.end(), [](unsigned char c) { return c > 32 && c < 127 && c != '+' && c != '#'; });
}
struct Config {
  std::string broker, username, password, device_id, prefix, discovery_prefix, ca_file;
  int port = 1883, interval = 5;
  bool tls = false, discovery = true, power_control = true;
  std::set<std::string> allowed_plugins;
  std::string root() const { return prefix + "/" + device_id; }
};
inline Config load_config() {
  auto value = parse(read_file(env("ONEKVM_EXTENSION_CONFIG") + "/config.json"));
  if (!json_object_is_type(value.get(), json_type_object)) throw std::runtime_error("Settings must be an object");
  Config result;
  result.broker = str(value.get(), "broker");
  result.port = number(value.get(), "broker_port", 1883);
  result.username = str(value.get(), "username");
  result.password = str(value.get(), "password");
  result.tls = boolean(value.get(), "tls");
  result.ca_file = str(value.get(), "ca_file", "/etc/ssl/certs/ca-certificates.crt");
  result.prefix = str(value.get(), "topic_prefix", "onekvm");
  result.discovery_prefix = str(value.get(), "discovery_prefix", "homeassistant");
  result.discovery = boolean(value.get(), "discovery", true);
  result.power_control = boolean(value.get(), "power_control", true);
  result.interval = number(value.get(), "state_interval", 5);
  auto identity = read_file(env("ONEKVM_MACHINE_ID_FILE", "/etc/machine-id"));
  while (!identity.empty() && std::isspace(static_cast<unsigned char>(identity.back()))) identity.pop_back();
  if (!identifier(identity)) throw std::runtime_error("Device identity is invalid");
  result.device_id = "onekvm-" + identity;
  const bool broker_valid = result.broker.size() <= 253 && std::all_of(result.broker.begin(), result.broker.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-' || c == ':'; });
  if (!broker_valid || result.port == 0 || result.interval < 2 || result.interval > 300 || !topic(result.prefix) || !topic(result.discovery_prefix)) throw std::runtime_error("Broker, topic or state interval is invalid");
  if (result.username.size() > 256 || result.password.size() > 1024 || result.username.find('\0') != std::string::npos || result.password.find('\0') != std::string::npos) throw std::runtime_error("Broker credentials are invalid");
  if (!result.password.empty() && result.username.empty()) throw std::runtime_error("Username is required when a password is configured");
  if (result.tls && (result.ca_file.empty() || result.ca_file.find('\0') != std::string::npos)) throw std::runtime_error("CA file is required for TLS");
  auto allowed = str(value.get(), "allowed_plugins");
  if (allowed.size() > 4096) throw std::runtime_error("Plugin allowlist is too long");
  std::istringstream list(allowed);
  std::string id;
  while (std::getline(list, id, ',')) {
    const auto begin = id.find_first_not_of(" \t\r\n");
    const auto end = id.find_last_not_of(" \t\r\n");
    id = begin == std::string::npos ? "" : id.substr(begin, end - begin + 1);
    if (!identifier(id)) throw std::runtime_error("Plugin allowlist is invalid");
    result.allowed_plugins.insert(id);
  }
  return result;
}
}
