#include <Kotonoha/integrations/RichPresence.hpp>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <stdexcept>
#include <vector>
#if defined(__linux__) && !defined(__ANDROID__)
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace std::chrono_literals;
using namespace Kotonoha::Integrations;

namespace {
using Clock = std::chrono::steady_clock;
struct Log {
  std::mutex mutex;
  std::condition_variable change;
  bool available = false, pauseConnect = false, throwOnPublish = false;
  bool throwOnClear = false;
  unsigned closes = 0, clears = 0;
  std::vector<Clock::time_point> connects, publishes;
  std::vector<std::string> details;
  std::thread::id worker;

  template <typename F> void wait(F test) {
    std::unique_lock<std::mutex> lock(mutex);
    const bool arrived = change.wait_for(lock, 3s, test);
    assert(arrived);
  }
};

class Fake final : public PresenceTransport {
public:
  explicit Fake(Log &log) : log_(log) {}
  bool connect() override {
    std::unique_lock<std::mutex> lock(log_.mutex);
    log_.worker = std::this_thread::get_id();
    log_.connects.push_back(Clock::now());
    log_.change.notify_all();
    log_.change.wait(lock, [&] { return !log_.pauseConnect; });
    return log_.available;
  }
  bool healthy() override {
    std::lock_guard<std::mutex> lock(log_.mutex);
    return log_.available;
  }
  bool publish(const std::string &details, std::int64_t timestamp) override {
    std::lock_guard<std::mutex> lock(log_.mutex);
    assert(timestamp == 123456 && log_.worker == std::this_thread::get_id());
    if (log_.throwOnPublish) {
      log_.throwOnPublish = false;
      throw std::runtime_error("injected");
    }
    log_.details.push_back(details);
    log_.publishes.push_back(Clock::now());
    log_.change.notify_all();
    return true;
  }
  void clear() override {
    std::lock_guard<std::mutex> lock(log_.mutex);
    ++log_.clears;
    if (log_.throwOnClear)
      throw std::runtime_error("injected");
  }
  void close() noexcept override {
    std::lock_guard<std::mutex> lock(log_.mutex);
    ++log_.closes;
    log_.change.notify_all();
  }
private:
  Log &log_;
};

void testReconnect() {
  Log log;
  RichPresence::Timing timing{100ms, 15ms, 30ms, 5ms};
  {
    RichPresence session(std::make_unique<Fake>(log), 123456, timing);
    session.setDetails("public");
    log.wait([&] { return log.connects.size() >= 4; });
    {
      std::lock_guard<std::mutex> lock(log.mutex);
      assert(log.details.empty());
      assert(log.connects[1] - log.connects[0] >= 15ms);
      assert(log.connects[2] - log.connects[1] >= 30ms);
      assert(log.connects[3] - log.connects[2] >= 30ms);
      log.pauseConnect = true;
      log.available = true;
    }
    log.wait([&] { return log.connects.size() >= 5; });
    session.setDetails("private fallback");
    {
      std::lock_guard<std::mutex> lock(log.mutex);
      log.pauseConnect = false;
      log.throwOnPublish = true;
    }
    log.change.notify_all();
    log.wait([&] { return log.details.size() == 1; });
    session.setDetails("queued public");
    session.setDetails("private fallback");
    // Once the first public update is superseded, a failed connection
    // and later reconnect must replay only the most recent value.
    {
      std::lock_guard<std::mutex> lock(log.mutex);
      log.available = false;
    }
    log.wait([&] { return log.closes >= 6; });
    {
      std::lock_guard<std::mutex> lock(log.mutex);
      log.available = true;
    }
    log.wait([&] { return log.details.size() == 2; });
    session.setDetails("next");
    log.wait([&] { return log.details.size() == 3; });
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i)
      writers.emplace_back([&] {
        for (int j = 0; j < 500; ++j)
          session.setDetails("next");
      });
    for (auto &writer : writers)
      writer.join();
    std::lock_guard<std::mutex> lock(log.mutex);
    assert((log.details == std::vector<std::string>{
                              "private fallback", "private fallback", "next"}));
    assert(log.publishes[2] - log.publishes[1] >= timing.interval);
    assert(log.worker != std::this_thread::get_id());
    log.throwOnClear = true;
  }
  assert(log.clears == 1 && log.closes >= 7);
}

void testShutdown() {
  Log log;
  {
    RichPresence session(std::make_unique<Fake>(log), 123456,
                         {200ms, 500ms, 500ms, 20ms});
    session.setDetails("pending");
    log.wait([&] { return log.closes != 0; });
  }
  assert(log.details.empty() && log.clears == 0);
  RichPresence nullSession(nullptr, 123456, {});
  nullSession.setDetails("ignored");
}
#if defined(__linux__) && !defined(__ANDROID__)
void testLinuxUnixSocketIpc() {
  assert(desktopPresenceAvailable());
  const auto tempDir =
      std::filesystem::temp_directory_path() /
      ("kotonoha-discord-ipc-" + std::to_string(::getpid()));
  std::error_code ec;
  std::filesystem::remove_all(tempDir, ec);

  const auto runSocketRoundTrip = [&](const std::filesystem::path &sockDir,
                                      int slot, bool sendPing,
                                      bool createStaleSlot0) {
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(sockDir);
    if (createStaleSlot0 && slot > 0) {
      // Create an unbound stale socket file on slot 0 to verify skip-to-next.
      const int staleFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
      assert(staleFd >= 0);
      struct sockaddr_un staleAddr{};
      staleAddr.sun_family = AF_UNIX;
      const std::string stalePath = (sockDir / "discord-ipc-0").string();
      assert(stalePath.size() < sizeof(staleAddr.sun_path));
      std::memcpy(staleAddr.sun_path, stalePath.c_str(), stalePath.size() + 1);
      assert(::bind(staleFd, reinterpret_cast<struct sockaddr *>(&staleAddr),
                    sizeof(staleAddr)) == 0);
      ::close(staleFd);
    }

    const std::string socketPath =
        (sockDir / ("discord-ipc-" + std::to_string(slot))).string();
    const int serverFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(serverFd >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(socketPath.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
    assert(::bind(serverFd, reinterpret_cast<struct sockaddr *>(&addr),
                  sizeof(addr)) == 0);
    assert(::listen(serverFd, 4) == 0);

    std::string handshakeBody, publishBody, pongBody, clearBody;
    std::thread server([&] {
      const int clientFd = ::accept(serverFd, nullptr, nullptr);
      if (clientFd < 0)
        return;
      const auto readFrame = [clientFd](std::uint32_t &op, std::string &body) {
        std::uint32_t hdr[2]{};
        if (::recv(clientFd, hdr, sizeof(hdr), MSG_WAITALL) != sizeof(hdr))
          return false;
        op = hdr[0];
        body.assign(hdr[1], '\0');
        if (hdr[1] &&
            ::recv(clientFd, body.data(), hdr[1], MSG_WAITALL) !=
                static_cast<ssize_t>(hdr[1]))
          return false;
        return true;
      };
      const auto writeFrame = [clientFd](std::uint32_t op,
                                         const std::string &body) {
        std::uint32_t hdr[2]{op, static_cast<std::uint32_t>(body.size())};
        (void)::send(clientFd, hdr, sizeof(hdr), MSG_NOSIGNAL);
        if (!body.empty())
          (void)::send(clientFd, body.data(), body.size(), MSG_NOSIGNAL);
      };
      std::uint32_t op = 0;
      if (readFrame(op, handshakeBody) && op == 0) {
        writeFrame(1, "{\"evt\":\"READY\",\"data\":{}}");
      }
      if (sendPing) {
        writeFrame(3, "{\"ping\":1}");
        if (readFrame(op, pongBody))
          assert(op == 4);
      }
      if (readFrame(op, publishBody) && op == 1) {
        writeFrame(1, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"1\"}");
      }
      (void)readFrame(op, clearBody);
      ::close(clientFd);
    });

    {
      auto transport = discordDesktop("1575710571171684434", "school_days_logo");
      assert(transport);
      assert(transport->connect());
      assert(transport->healthy());
      assert(transport->publish("Episode 01", 1700000000));
      transport->clear();
      transport->close();
    }

    server.join();
    ::close(serverFd);

    assert(handshakeBody.find("\"client_id\":\"1575710571171684434\"") !=
           std::string::npos);
    if (sendPing)
      assert(pongBody == "{\"ping\":1}");
    assert(publishBody.find("\"details\":\"Episode 01\"") != std::string::npos);
    assert(publishBody.find("\"large_image\":\"school_days_logo\"") !=
           std::string::npos);
    assert(clearBody.find("\"activity\":null") != std::string::npos);
  };

  const char *prevXdg = std::getenv("XDG_RUNTIME_DIR");
  const std::string savedXdg = prevXdg ? prevXdg : "";
  ::setenv("XDG_RUNTIME_DIR", tempDir.c_str(), 1);

  // 1. Standard native socket + PING/PONG + clear on close.
  runSocketRoundTrip(tempDir, 0, true, false);
  // 2. Flatpak official Discord socket path.
  runSocketRoundTrip(tempDir / "app" / "com.discordapp.Discord", 0, false, false);
  // 3. Snap official Discord socket path + skip stale slot 0 to slot 1.
  runSocketRoundTrip(tempDir / "snap.discord", 1, false, true);

  // 4. Discord absent: connect() returns false cleanly; SIGPIPE-safe after drop.
  std::filesystem::remove_all(tempDir, ec);
  std::filesystem::create_directories(tempDir);
  {
    auto absent = discordDesktop("1575710571171684434", {});
    assert(!absent->connect());
  }

  // 5. Mid-session peer disconnect must not raise SIGPIPE and must report unhealthy.
  {
    const std::string socketPath = (tempDir / "discord-ipc-0").string();
    const int serverFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(serverFd >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
    assert(::bind(serverFd, reinterpret_cast<struct sockaddr *>(&addr),
                  sizeof(addr)) == 0);
    assert(::listen(serverFd, 2) == 0);
    std::thread server([&] {
      const int clientFd = ::accept(serverFd, nullptr, nullptr);
      if (clientFd < 0)
        return;
      std::uint32_t hdr[2]{};
      if (::recv(clientFd, hdr, sizeof(hdr), MSG_WAITALL) == sizeof(hdr)) {
        std::string body(hdr[1], '\0');
        if (hdr[1])
          (void)::recv(clientFd, body.data(), hdr[1], MSG_WAITALL);
        const std::string ready = "{\"evt\":\"READY\",\"data\":{}}";
        std::uint32_t rhdr[2]{1, static_cast<std::uint32_t>(ready.size())};
        (void)::send(clientFd, rhdr, sizeof(rhdr), MSG_NOSIGNAL);
        (void)::send(clientFd, ready.data(), ready.size(), MSG_NOSIGNAL);
      }
      // Drop connection abruptly while client is still alive.
      ::close(clientFd);
    });
    auto transport = discordDesktop("1575710571171684434", {});
    assert(transport->connect());
    server.join();
    assert(!transport->healthy() || !transport->publish("Main Menu", 1700000001));
    transport->close();
    ::close(serverFd);
  }

  if (prevXdg)
    ::setenv("XDG_RUNTIME_DIR", savedXdg.c_str(), 1);
  else
    ::unsetenv("XDG_RUNTIME_DIR");
  std::filesystem::remove_all(tempDir, ec);
}

void testLinuxRichPresenceLifecycle() {
  // End-to-end test coupling the real RichPresence worker thread to the real
  // Linux DiscordUnixSocket transport across startup-absent -> connect ->
  // publish -> abrupt peer drop -> auto-reconnect -> republish -> exit clear.
  const auto tempDir =
      std::filesystem::temp_directory_path() /
      ("kotonoha-discord-lifecycle-" + std::to_string(::getpid()));
  std::error_code ec;
  std::filesystem::remove_all(tempDir, ec);
  std::filesystem::create_directories(tempDir);

  const char *prevXdg = std::getenv("XDG_RUNTIME_DIR");
  const std::string savedXdg = prevXdg ? prevXdg : "";
  ::setenv("XDG_RUNTIME_DIR", tempDir.c_str(), 1);

  std::mutex mu;
  std::condition_variable cv;
  std::vector<std::string> handshakes;
  std::vector<std::string> publishedBodies;
  std::string clearBody;
  bool allowDropFirst = false;
  bool firstDropped = false;
  bool secondPublished = false;

  const auto readFrame = [](int fd, std::uint32_t &op, std::string &body) {
    std::uint32_t hdr[2]{};
    if (::recv(fd, hdr, sizeof(hdr), MSG_WAITALL) != sizeof(hdr))
      return false;
    op = hdr[0];
    body.assign(hdr[1], '\0');
    if (hdr[1] &&
        ::recv(fd, body.data(), hdr[1], MSG_WAITALL) !=
            static_cast<ssize_t>(hdr[1]))
      return false;
    return true;
  };
  const auto writeFrame = [](int fd, std::uint32_t op, const std::string &body) {
    std::uint32_t hdr[2]{op, static_cast<std::uint32_t>(body.size())};
    (void)::send(fd, hdr, sizeof(hdr), MSG_NOSIGNAL);
    if (!body.empty())
      (void)::send(fd, body.data(), body.size(), MSG_NOSIGNAL);
  };

  int serverFd = -1;
  std::thread server;
  const std::string socketPath = (tempDir / "discord-ipc-0").string();

  {
    RichPresence::Timing fast{80ms, 20ms, 40ms, 10ms};
    RichPresence session(
        discordDesktop("1575710571171684434", "school_days_logo"), 1700001234,
        fast);
    session.setDetails("Main Menu");
    // Let the worker attempt connecting while Discord Desktop is absent.
    std::this_thread::sleep_for(60ms);

    // Now start the mock Discord Unix socket server.
    serverFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(serverFd >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(socketPath.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
    assert(::bind(serverFd, reinterpret_cast<struct sockaddr *>(&addr),
                  sizeof(addr)) == 0);
    assert(::listen(serverFd, 4) == 0);

    server = std::thread([&] {
      // Session 1: accept, handshake, receive initial publish, then drop peer.
      const int c1 = ::accept(serverFd, nullptr, nullptr);
      if (c1 < 0)
        return;
      std::uint32_t op = 0;
      std::string body;
      if (readFrame(c1, op, body) && op == 0) {
        {
          std::lock_guard<std::mutex> lock(mu);
          handshakes.push_back(body);
        }
        writeFrame(c1, 1, "{\"evt\":\"READY\",\"data\":{}}");
      }
      if (readFrame(c1, op, body) && op == 1) {
        writeFrame(c1, 1, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"1\"}");
        {
          std::lock_guard<std::mutex> lock(mu);
          publishedBodies.push_back(body);
        }
        cv.notify_all();
      }
      {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait_for(lock, 3s, [&] { return allowDropFirst; });
      }
      ::close(c1);
      {
        std::lock_guard<std::mutex> lock(mu);
        firstDropped = true;
      }
      cv.notify_all();

      // Session 2: accept automatic reconnect, receive republished latest state,
      // then receive activity:null clear frame on RichPresence destruction.
      const int c2 = ::accept(serverFd, nullptr, nullptr);
      if (c2 < 0)
        return;
      if (readFrame(c2, op, body) && op == 0) {
        {
          std::lock_guard<std::mutex> lock(mu);
          handshakes.push_back(body);
        }
        writeFrame(c2, 1, "{\"evt\":\"READY\",\"data\":{}}");
      }
      while (readFrame(c2, op, body)) {
        if (op == 1 && body.find("\"activity\":null") != std::string::npos) {
          std::lock_guard<std::mutex> lock(mu);
          clearBody = body;
          cv.notify_all();
          break;
        }
        if (op == 1) {
          writeFrame(c2, 1, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"2\"}");
          std::lock_guard<std::mutex> lock(mu);
          publishedBodies.push_back(body);
          if (body.find("\"details\":\"Episode 02\"") != std::string::npos)
            secondPublished = true;
          cv.notify_all();
        }
      }
      ::close(c2);
    });

    {
      std::unique_lock<std::mutex> lock(mu);
      assert(cv.wait_for(lock, 3s, [&] { return !publishedBodies.empty(); }));
      assert(publishedBodies[0].find("\"details\":\"Main Menu\"") !=
             std::string::npos);
      allowDropFirst = true;
    }
    cv.notify_all();

    {
      std::unique_lock<std::mutex> lock(mu);
      assert(cv.wait_for(lock, 3s, [&] { return firstDropped; }));
    }

    // Coalesce two rapid updates across reconnect -> latest ("Episode 02") wins.
    session.setDetails("Episode 01");
    session.setDetails("Episode 02");
    {
      std::unique_lock<std::mutex> lock(mu);
      assert(cv.wait_for(lock, 5s, [&] { return secondPublished; }));
    }
  } // ~RichPresence() must send activity:null clear frame and join cleanly.

  if (server.joinable())
    server.join();
  if (serverFd >= 0)
    ::close(serverFd);

  assert(handshakes.size() == 2);
  for (const auto &hs : handshakes)
    assert(hs.find("\"client_id\":\"1575710571171684434\"") != std::string::npos);
  assert(publishedBodies.back().find("\"details\":\"Episode 02\"") !=
         std::string::npos);
  assert(publishedBodies.back().find("\"large_image\":\"school_days_logo\"") !=
         std::string::npos);
  assert(publishedBodies.back().find("\"start\":1700001234") !=
         std::string::npos);
  assert(clearBody.find("\"activity\":null") != std::string::npos);

  if (prevXdg)
    ::setenv("XDG_RUNTIME_DIR", savedXdg.c_str(), 1);
  else
    ::unsetenv("XDG_RUNTIME_DIR");
  std::filesystem::remove_all(tempDir, ec);
}
#endif
} // namespace

int main() {
  testReconnect();
  testShutdown();
#if defined(__linux__) && !defined(__ANDROID__)
  testLinuxUnixSocketIpc();
  testLinuxRichPresenceLifecycle();
#endif
}
