#pragma once
#include "config.hpp"

namespace mqtt {
using DiscoveryTopics = std::set<std::string>;

inline std::string_view discovery_id(std::string_view name, const Config &config) {
  if (name.size() > 512 || !name.ends_with("/config")) return {};
  name.remove_suffix(7);
  const auto entity = name.rfind('/');
  if (entity == std::string_view::npos) return {};
  const auto id = name.substr(entity + 1);
  name = name.substr(0, entity);
  const auto device = name.rfind('/');
  if (device == std::string_view::npos || name.substr(device + 1) != config.device_id) return {};
  name = name.substr(0, device);
  const auto type = name.rfind('/');
  if (type == std::string_view::npos || !topic(std::string(name.substr(0, type)))) return {};
  const auto component = name.substr(type + 1);
  if (component != "button" && component != "sensor" && component != "binary_sensor") return {};
  const auto separator = id.find("__");
  if (separator == std::string_view::npos) return identifier(std::string(id)) ? id : std::string_view{};
  if (identifier(std::string(id.substr(0, separator))) && identifier(std::string(id.substr(separator + 2)))) return id;
  return {};
}

inline DiscoveryTopics load_discovery(std::string_view contents, const Config &config) {
  auto list = parse(contents);
  if (!json_object_is_type(list.get(), json_type_array)) throw std::runtime_error("Invalid discovery ledger");
  DiscoveryTopics topics;
  for (std::size_t i = 0; i < json_object_array_length(list.get()); ++i) {
    auto *value = json_object_array_get_idx(list.get(), i);
    if (!json_object_is_type(value, json_type_string)) continue;
    std::string name(json_object_get_string(value), json_object_get_string_len(value));
    if (!discovery_id(name, config).empty()) topics.insert(std::move(name));
  }
  return topics;
}

inline std::string save_discovery(const DiscoveryTopics &topics) {
  JSON list(json_object_new_array());
  for (const auto &name : topics) json_object_array_add(list.get(), json_object_new_string(name.c_str()));
  auto contents = dump(list.get());
  if (contents.size() > (1U << 20)) throw std::runtime_error("Discovery ledger exceeds 1 MiB");
  return contents;
}
}
