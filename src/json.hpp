#pragma once
#include <json-c/json.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mqtt {
struct DeleteJSON { void operator()(json_object *value) const { if (value) json_object_put(value); } };
using JSON = std::unique_ptr<json_object, DeleteJSON>;
inline JSON parse(std::string_view input) {
  if (input.size() > (1U << 20)) throw std::runtime_error("JSON exceeds 1 MiB");
  auto *tokener = json_tokener_new_ex(32);
  if (!tokener) throw std::runtime_error("JSON allocation failed");
  json_tokener_set_flags(tokener, JSON_TOKENER_STRICT);
  // A trailing delimiter also completes scalar JSON values.
  const std::string text = std::string(input) + "\n";
  JSON result(json_tokener_parse_ex(tokener, text.data(), static_cast<int>(text.size())));
  const bool valid = json_tokener_get_error(tokener) == json_tokener_success && json_tokener_get_parse_end(tokener) == text.size();
  json_tokener_free(tokener);
  if (!valid) throw std::runtime_error("Invalid JSON");
  return result;
}
inline json_object *get(json_object *object, const char *key) {
  json_object *value = nullptr;
  if (json_object_is_type(object, json_type_object)) json_object_object_get_ex(object, key, &value);
  return value;
}
inline std::string str(json_object *object, const char *key, std::string fallback = {}) {
  auto *value = get(object, key);
  if (!value) return fallback;
  if (!json_object_is_type(value, json_type_string)) throw std::runtime_error(std::string(key) + " must be a string");
  return std::string(json_object_get_string(value), json_object_get_string_len(value));
}
inline int number(json_object *object, const char *key, int fallback) {
  auto *value = get(object, key);
  if (!value) return fallback;
  if (!json_object_is_type(value, json_type_int)) throw std::runtime_error(std::string(key) + " must be an integer");
  const auto integer = json_object_get_int64(value);
  if (integer < 0 || integer > 65535) throw std::runtime_error(std::string(key) + " is out of range");
  return static_cast<int>(integer);
}
inline bool boolean(json_object *object, const char *key, bool fallback = false) {
  auto *value = get(object, key);
  if (!value) return fallback;
  if (!json_object_is_type(value, json_type_boolean)) throw std::runtime_error(std::string(key) + " must be a boolean");
  return json_object_get_boolean(value);
}
inline std::string dump(json_object *object) { return object ? json_object_to_json_string_ext(object, JSON_C_TO_STRING_PLAIN) : "null"; }
inline void set(json_object *object, const char *key, const std::string &value) { json_object_object_add(object, key, json_object_new_string_len(value.data(), value.size())); }
inline void set(json_object *object, const char *key, const char *value) { set(object, key, std::string(value)); }
inline void set(json_object *object, const char *key, bool value) { json_object_object_add(object, key, json_object_new_boolean(value)); }
}
