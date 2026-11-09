#pragma once
#include "json.hpp"
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace mqtt {
inline std::string env(const char *name, const std::string &fallback = {}) {
  const char *value = std::getenv(name);
  return value ? value : fallback;
}
inline JSON control(std::string_view method, std::string_view path, json_object *body = nullptr) {
  const auto socket_path = env("ONEKVM_CONTROL_SOCKET", "/run/onekvm/extension-control.sock");
  if (socket_path.size() >= sizeof(sockaddr_un::sun_path)) throw std::runtime_error("Control socket path is too long");
  const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) throw std::runtime_error("Control socket unavailable");
  struct Close { int fd; ~Close() { close(fd); } } close_socket{fd};
  const timeval timeout{15, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  std::memcpy(address.sun_path, socket_path.c_str(), socket_path.size() + 1);
  if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) throw std::runtime_error("Core control API unavailable");
  const std::string payload = body ? dump(body) : "";
  const std::string request = std::string(method) + " " + std::string(path) + " HTTP/1.1\r\nHost: unix\r\nX-OneKVM-Extension: mqtt\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
  std::size_t offset = 0;
  while (offset < request.size()) {
    const auto count = send(fd, request.data() + offset, request.size() - offset, MSG_NOSIGNAL);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) throw std::runtime_error("Core request failed");
    offset += static_cast<std::size_t>(count);
  }
  std::string response;
  std::array<char, 4096> buffer{};
  for (;;) {
    const auto count = recv(fd, buffer.data(), buffer.size(), 0);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0) throw std::runtime_error("Core response failed");
    if (count == 0) break;
    response.append(buffer.data(), static_cast<std::size_t>(count));
    if (response.size() > (1U << 20)) throw std::runtime_error("Core response exceeds 1 MiB");
  }
  const auto boundary = response.find("\r\n\r\n");
  if (boundary == std::string::npos || response.size() < 12 || response.substr(9, 3) != "200") throw std::runtime_error("Core rejected the request");
  return parse(response.substr(boundary + 4));
}
}
