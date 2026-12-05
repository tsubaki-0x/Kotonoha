#include <Kotonoha/integrations/RichPresence.hpp>

#include <json-c/json.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace Kotonoha::Integrations {
namespace {
using Clock = std::chrono::steady_clock;
using Json = std::unique_ptr<json_object, decltype(&json_object_put)>;

std::string quote(const std::string &text) {
  Json value(
      json_object_new_string_len(text.data(), static_cast<int>(text.size())),
      json_object_put);
  if (!value)
    throw std::bad_alloc();
  return json_object_to_json_string_ext(value.get(), JSON_C_TO_STRING_PLAIN);
}

const char *field(json_object *obj, const char *key) {
  json_object *item = nullptr;
  return json_object_object_get_ex(obj, key, &item) &&
                 json_object_is_type(item, json_type_string)
             ? json_object_get_string(item)
             : "";
}

std::vector<std::string> candidateSocketDirectories() {
  std::vector<std::string> dirs;
  const auto addUnique = [&dirs](const std::string &path) {
    if (path.empty())
      return;
    for (const auto &existing : dirs)
      if (existing == path)
        return;
    dirs.push_back(path);
  };
  if (const char *xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
    const std::string base(xdg);
    addUnique(base);
    addUnique(base + "/app/com.discordapp.Discord");
    addUnique(base + "/app/com.discordapp.DiscordCanary");
    addUnique(base + "/app/com.discordapp.DiscordPTB");
    addUnique(base + "/snap.discord");
    addUnique(base + "/snap.discord-canary");
    addUnique(base + "/snap.discord-ptb");
  } else {
    const std::string runUser = "/run/user/" + std::to_string(::getuid());
    addUnique(runUser);
    addUnique(runUser + "/app/com.discordapp.Discord");
    addUnique(runUser + "/app/com.discordapp.DiscordCanary");
    addUnique(runUser + "/app/com.discordapp.DiscordPTB");
    addUnique(runUser + "/snap.discord");
    addUnique(runUser + "/snap.discord-canary");
    addUnique(runUser + "/snap.discord-ptb");
  }
  for (const char *var : {"TMPDIR", "TMP", "TEMP"}) {
    if (const char *val = std::getenv(var); val && *val)
      addUnique(val);
  }
  addUnique("/tmp");
  return dirs;
}

class DiscordUnixSocket final : public PresenceTransport {
public:
  DiscordUnixSocket(std::string id, std::string image)
      : id_(std::move(id)), image_(std::move(image)) {}
  ~DiscordUnixSocket() override { close(); }

  bool connect() override {
    close();
    const auto dirs = candidateSocketDirectories();
    for (const auto &dir : dirs) {
      for (int index = 0; index < 10; ++index) {
        const std::string path = dir + "/discord-ipc-" + std::to_string(index);
        if (tryConnect(path)) {
          if (sendFrame(0, "{\"v\":1,\"client_id\":" + quote(id_) + "}") &&
              waitReply(true))
            return true;
          close();
        }
      }
    }
    return false;
  }

  bool healthy() override { return pump(nullptr, false); }

  bool publish(const std::string &details, std::int64_t start) override {
    std::string body = "{\"type\":0,\"details\":" + quote(details) +
                       ",\"timestamps\":{\"start\":" + std::to_string(start) +
                       "}";
    if (!image_.empty())
      body += ",\"assets\":{\"large_image\":" + quote(image_) + "}";
    return activity(body + "}") && waitReply(false);
  }

  void clear() override { (void)activity("null"); }

  void close() noexcept override {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

private:
  bool tryConnect(const std::string &path) {
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path))
      return false;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
      return false;
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
      (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    if (::connect(fd, reinterpret_cast<struct sockaddr *>(&addr),
                  sizeof(addr)) == 0) {
      fd_ = fd;
      return true;
    }
    if (errno == EINPROGRESS) {
      struct pollfd pfd{fd, POLLOUT, 0};
      int err = 0;
      socklen_t len = sizeof(err);
      if (::poll(&pfd, 1, 200) > 0 &&
          ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) {
        fd_ = fd;
        return true;
      }
    }
    ::close(fd);
    return false;
  }

  bool transfer(void *data, std::size_t length, bool writing) {
    auto *bytes = static_cast<char *>(data);
    std::size_t done = 0;
    const auto deadline = Clock::now() + std::chrono::milliseconds(300);
    while (done < length) {
      const auto remaining =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              deadline - Clock::now())
              .count();
      if (remaining <= 0)
        return false;
      struct pollfd pfd{fd_, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
      const int ready = ::poll(&pfd, 1, static_cast<int>(remaining));
      if (ready < 0) {
        if (errno == EINTR)
          continue;
        return false;
      }
      if (ready == 0)
        return false;
      const ssize_t n = writing
                            ? ::send(fd_, bytes + done, length - done,
                                     MSG_NOSIGNAL)
                            : ::recv(fd_, bytes + done, length - done, 0);
      if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
          continue;
        return false;
      }
      if (n == 0)
        return false;
      done += static_cast<std::size_t>(n);
    }
    return true;
  }

  bool sendFrame(std::uint32_t opcode, const std::string &json) {
    if (fd_ < 0)
      return false;
    const auto length = static_cast<std::uint32_t>(json.size());
    std::vector<char> frame(8 + length);
    std::memcpy(frame.data(), &opcode, 4);
    std::memcpy(frame.data() + 4, &length, 4);
    std::memcpy(frame.data() + 8, json.data(), length);
    return transfer(frame.data(), frame.size(), true);
  }

  bool activity(const std::string &payload) {
    nonce_ = std::to_string(++sequence_);
    return sendFrame(
        1, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":" + quote(nonce_) +
               ",\"args\":{\"pid\":" + std::to_string(::getpid()) +
               ",\"activity\":" + payload + "}}");
  }

  bool waitReply(bool handshake) {
    const auto until = Clock::now() + std::chrono::milliseconds(900);
    do {
      bool received = false;
      if (!pump(&received, handshake))
        return false;
      if (received)
        return true;
      struct pollfd pfd{fd_, POLLIN, 0};
      (void)::poll(&pfd, 1, 10);
    } while (Clock::now() < until);
    return false;
  }

  bool pump(bool *received, bool handshake) {
    if (fd_ < 0)
      return false;
    struct pollfd pfd{fd_, POLLIN, 0};
    const int ready = ::poll(&pfd, 1, 0);
    if (ready < 0)
      return errno == EINTR;
    if (pfd.revents & (POLLERR | POLLNVAL))
      return false;
    if ((pfd.revents & POLLHUP) && !(pfd.revents & POLLIN))
      return false;
    if (ready == 0)
      return true;
    std::array<std::uint32_t, 2> header{};
    const ssize_t peeked =
        ::recv(fd_, header.data(), sizeof(header), MSG_PEEK);
    if (peeked == 0)
      return false;
    if (peeked < 0)
      return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    if (static_cast<std::size_t>(peeked) < sizeof(header))
      return true;
    const auto length = header[1];
    if (length > 64 * 1024)
      return false;
    if (!transfer(header.data(), sizeof(header), false))
      return false;
    std::string body(length, '\0');
    if (length && !transfer(body.data(), length, false))
      return false;
    if (header[0] == 3)
      return sendFrame(4, body);
    if (header[0] != 1)
      return header[0] == 4;
    Json obj(json_tokener_parse(body.c_str()), json_object_put);
    if (!obj || !json_object_is_type(obj.get(), json_type_object) ||
        std::strcmp(field(obj.get(), "evt"), "ERROR") == 0)
      return false;
    if (received) {
      *received = handshake
                      ? std::strcmp(field(obj.get(), "evt"), "READY") == 0
                      : std::strcmp(field(obj.get(), "cmd"), "SET_ACTIVITY") ==
                                0 &&
                            nonce_ == field(obj.get(), "nonce");
    }
    return true;
  }

  std::string id_, image_, nonce_;
  std::uint64_t sequence_ = 0;
  int fd_ = -1;
};
} // namespace

bool desktopPresenceAvailable() noexcept { return true; }
std::unique_ptr<PresenceTransport> discordDesktop(std::string id,
                                                  std::string image) {
  return std::make_unique<DiscordUnixSocket>(std::move(id), std::move(image));
}
} // namespace Kotonoha::Integrations
