#pragma once
#include "config.hpp"
#include <map>

namespace mqtt {
struct Entity {
  std::string id, component, name, source, registry_id, arguments = "{}", state_key, unit, device_class;
  std::uint64_t generation = 0;
  bool operator==(const Entity &) const = default;
};
inline std::map<std::string, Entity> entities(json_object *registry, const Config &config) {
  if (!json_object_is_type(registry, json_type_array)) throw std::runtime_error("Invalid entity registry");
  std::map<std::string, Entity> result;
  for (std::size_t i = 0; i < json_object_array_length(registry); ++i) {
    auto *entry = json_object_array_get_idx(registry, i);
    try {
      if (str(entry, "point") != "extend.mqtt" || number(entry, "version", 0) != 1) continue;
      Entity entity;
      entity.source = str(entry, "source");
      entity.registry_id = str(entry, "id");
      const auto prefix = entity.source + "/";
      if (!identifier(entity.source) || !config.allowed_plugins.contains(entity.source) || !entity.registry_id.starts_with(prefix)) continue;
      const auto local = entity.registry_id.substr(prefix.size());
      auto *generation = get(entry, "generation");
      if (!identifier(local) || !generation || !json_object_is_type(generation, json_type_int) || json_object_get_int64(generation) < 0 || str(entry, "method").empty()) continue;
      entity.generation = json_object_get_uint64(generation);
      entity.id = entity.source + "__" + local;
      auto *data = get(entry, "data");
      entity.component = str(data, "component");
      entity.name = str(data, "name");
      entity.state_key = str(data, "state_key");
      entity.unit = str(data, "unit_of_measurement");
      entity.device_class = str(data, "device_class");
      if (entity.name.empty() || entity.name.size() > 256 || entity.unit.size() > 32 || entity.device_class.size() > 63) continue;
      if (entity.component != "button" && entity.component != "sensor" && entity.component != "binary_sensor") continue;
      if (entity.component != "button" && (entity.state_key.empty() || entity.state_key.size() > 63 || !std::all_of(entity.state_key.begin(), entity.state_key.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; }))) continue;
      if (auto *arguments = get(data, "arguments")) {
        if (!json_object_is_type(arguments, json_type_object)) continue;
        entity.arguments = dump(arguments);
      }
      result.emplace(entity.id, std::move(entity));
    } catch (const std::exception &) { /* Invalid declarations do not become entities. */ }
  }
  return result;
}
inline JSON invocation(const Entity &entity) {
  JSON request(json_object_new_object());
  set(request.get(), "id", entity.registry_id);
  json_object_object_add(request.get(), "generation", json_object_new_uint64(entity.generation));
  json_object_object_add(request.get(), "arguments", parse(entity.arguments).release());
  return request;
}
}
