#pragma once
#include "control.hpp"
#include <filesystem>
#include <fcntl.h>

namespace mqtt {
class UserdataWrite {
  struct Socket {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    ~Socket() { if (fd >= 0) close(fd); }
  } connection;

  void acknowledge() const {
    std::array<char, 3> reply{};
    std::size_t offset = 0;
    while (offset < reply.size()) {
      const auto count = recv(connection.fd, reply.data() + offset, reply.size() - offset, 0);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) throw std::runtime_error("Userdata write service did not acknowledge the request");
      offset += static_cast<std::size_t>(count);
    }
    if (std::string_view(reply.data(), reply.size()) != "ok\n") {
      throw std::runtime_error("Userdata write service rejected the request");
    }
  }

public:
  UserdataWrite() {
    const auto path = env("ONEKVM_EXTENSION_USERDATA_WRITE_SOCKET", "/run/onekvm/extension-userdata-write.sock");
    sockaddr_un address{};
    if (connection.fd < 0 || path.empty() || path.size() >= sizeof(address.sun_path)) {
      throw std::runtime_error("Userdata write service socket is unavailable");
    }
    const timeval timeout{15, 0};
    if (setsockopt(connection.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        setsockopt(connection.fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0) {
      throw std::runtime_error("Cannot set userdata write service timeout");
    }
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (connect(connection.fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
        send(connection.fd, "W", 1, MSG_NOSIGNAL) != 1) {
      throw std::runtime_error("Cannot request a userdata write window");
    }
    acknowledge();
  }
  UserdataWrite(const UserdataWrite &) = delete;
  UserdataWrite &operator=(const UserdataWrite &) = delete;

  void finish() const {
    if (shutdown(connection.fd, SHUT_WR) != 0) throw std::runtime_error("Cannot release the userdata write window");
    acknowledge();
  }
};

inline void write_userdata(const std::filesystem::path &path, std::string_view contents) {
  UserdataWrite lease;
  struct TemporaryFile {
    std::string name;
    int fd = -1;
    ~TemporaryFile() {
      if (fd >= 0) close(fd);
      if (!name.empty()) unlink(name.c_str());
    }
  } temporary{path.string() + ".tmp"};
  if (unlink(temporary.name.c_str()) != 0 && errno != ENOENT) {
    throw std::runtime_error("Cannot remove an interrupted discovery ledger write");
  }
  temporary.fd = open(temporary.name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (temporary.fd < 0) throw std::runtime_error("Cannot create discovery ledger");
  while (!contents.empty()) {
    const auto count = write(temporary.fd, contents.data(), contents.size());
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) throw std::runtime_error("Cannot write discovery ledger");
    contents.remove_prefix(static_cast<std::size_t>(count));
  }
  if (fsync(temporary.fd) != 0) throw std::runtime_error("Cannot sync discovery ledger");
  const int closed = close(temporary.fd);
  temporary.fd = -1;
  if (closed != 0) throw std::runtime_error("Cannot close discovery ledger");
  std::filesystem::rename(temporary.name, path);
  temporary.name.clear();
  const int directory = open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory < 0) throw std::runtime_error("Cannot open discovery ledger directory");
  const int synced = fsync(directory);
  close(directory);
  if (synced != 0) throw std::runtime_error("Cannot sync discovery ledger directory");
  lease.finish();
}
}
