#include <Kotonoha/Filesystem/Adapters/StreamAdapter.hpp>
#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/components/ForcedSubtitleRenderer.hpp>
#include <Kotonoha/components/InGameMenu.hpp>
#include <Kotonoha/components/SettingsMenu.hpp>
#include <Kotonoha/components/VNBacklog.hpp>
#include <Kotonoha/components/VNManager.hpp>
#include <Kotonoha/components/VNTextBox.hpp>
#include <Kotonoha/core/Config.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/UI.hpp>
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
#include <Kotonoha/debug/DebugOverlay.hpp>
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
#include <Kotonoha/debug/DubbingOverlay.hpp>
#endif
#include <Kotonoha/events/BackAction.hpp>
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
#include <Kotonoha/mcp/MCPServer.hpp>
#endif
#include <Kotonoha/mobile/AndroidDisplay.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>
#include <Kotonoha/script/TimelinePlayer.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <condition_variable>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace Kotonoha {
namespace {
// When HTML5 media is unexpectedly paused by the browser or its controls,
// freeze the story clock as well. The browser bridge excludes intentional
// pauses, loading, completed playback and failed media sessions.
bool browserMediaPlaybackBlocked() {
#ifdef __EMSCRIPTEN__
  return EM_ASM_INT({
           const callback = globalThis["KotonohaMediaPlaybackBlocked"];
           return typeof callback == "function" && callback() ? 1 : 0;
         }) != 0;
#else
  return false;
#endif
}

#ifdef __EMSCRIPTEN__
// SDL's default Emscripten logger sends every priority to console.error.
// Route informational messages to their matching browser console level.
void browserLogOutput(void *, int, SDL_LogPriority priority,
                      const char *message) {
  EM_ASM(
      {
        const level = $1;
        const method = level <= 3 ? "debug"
                       : level == 4 ? "info"
                       : level == 5 ? "warn"
                                    : "error";
        (console[method] || console.log).call(console, UTF8ToString($0));
      },
      message, static_cast<int>(priority));
}
#endif

// Only activation/motion events are blocked during a browser media pause.
bool interactiveInput(EventRef event) {
  switch (event.type) {
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
  case SDL_EVENT_TEXT_INPUT:
  case SDL_EVENT_TEXT_EDITING:
  case SDL_EVENT_MOUSE_MOTION:
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
  case SDL_EVENT_MOUSE_WHEEL:
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_MOTION:
  case SDL_EVENT_FINGER_CANCELED:
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
  case SDL_EVENT_GAMEPAD_BUTTON_UP:
  case SDL_EVENT_GAMEPAD_AXIS_MOTION:
  case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
  case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
  case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
    return true;
  default:
    return false;
  }
}

// SDL_ConvertEventToRenderCoordinates() reads the renderer's *current*
// logical presentation. Input dispatch needs both the Screen (stretch) and the
// Novel (letterbox) mappings in the same event, which previously meant calling
// configureRenderSpace() twice per event and mutating renderer state 60-144
// times a second. Reproduce SDL's mapping mathematically instead, leaving the
// renderer in whatever space the frame loop established.
// Mirror SDL_RenderCoordinatesFromWindow() without mutating the renderer:
// events arrive in window (point) coordinates, SDL first scales them into
// output pixels (dpi_scale = output/window), then applies the logical
// presentation transform. Omitting the DPI step shifted every pointer by 2x on
// Retina macOS and on browsers with devicePixelRatio > 1, which made hotspots
// look completely unresponsive.
void mapLogicalPoint(float &x, float &y, float &scaleX, float &scaleY,
                     int outputW, int outputH, int windowW, int windowH,
                     int logicalW, int logicalH, bool letterbox) noexcept {
  if (outputW <= 0 || outputH <= 0 || windowW <= 0 || windowH <= 0 ||
      logicalW <= 0 || logicalH <= 0)
    return;
  const float dpiX = static_cast<float>(outputW) / windowW;
  const float dpiY = static_cast<float>(outputH) / windowH;
  x *= dpiX;
  y *= dpiY;
  if (letterbox) {
    const float scale = std::min(static_cast<float>(outputW) / logicalW,
                                 static_cast<float>(outputH) / logicalH);
    if (scale <= 0.0f)
      return;
    const float offsetX = (outputW - logicalW * scale) * 0.5f;
    const float offsetY = (outputH - logicalH * scale) * 0.5f;
    x = (x - offsetX) / scale;
    y = (y - offsetY) / scale;
    scaleX = dpiX / scale;
    scaleY = dpiY / scale;
  } else {
    scaleX = dpiX * logicalW / static_cast<float>(outputW);
    scaleY = dpiY * logicalH / static_cast<float>(outputH);
    x *= logicalW / static_cast<float>(outputW);
    y *= logicalH / static_cast<float>(outputH);
  }
}

bool convertEventCoordinates(const SDL_Event *source, int outputW, int outputH,
                             int windowW, int windowH, int logicalW,
                             int logicalH, bool letterbox,
                             SDL_Event &target) noexcept {
  target = *source;
  if (outputW <= 0 || outputH <= 0 || logicalW <= 0 || logicalH <= 0)
    return true;
  switch (source->type) {
  case SDL_EVENT_MOUSE_MOTION: {
    float sx = 1.0f, sy = 1.0f;
    mapLogicalPoint(target.motion.x, target.motion.y, sx, sy, outputW, outputH,
                    windowW, windowH, logicalW, logicalH, letterbox);
    target.motion.xrel *= sx;
    target.motion.yrel *= sy;
    break;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    float sx = 1.0f, sy = 1.0f;
    mapLogicalPoint(target.button.x, target.button.y, sx, sy, outputW, outputH,
                    windowW, windowH, logicalW, logicalH, letterbox);
    break;
  }
  case SDL_EVENT_MOUSE_WHEEL: {
    // wheel.x/y are scroll deltas; the pointer lives in mouse_x/mouse_y, as
    // SDL_ConvertEventToRenderCoordinates() does.
    float sx = 1.0f, sy = 1.0f;
    mapLogicalPoint(target.wheel.mouse_x, target.wheel.mouse_y, sx, sy, outputW,
                    outputH, windowW, windowH, logicalW, logicalH, letterbox);
    break;
  }
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_MOTION:
  case SDL_EVENT_FINGER_CANCELED: {
    // Touch positions are normalized to the window, not the output pixels.
    float x = source->tfinger.x * windowW;
    float y = source->tfinger.y * windowH;
    float sx = 1.0f, sy = 1.0f;
    mapLogicalPoint(x, y, sx, sy, outputW, outputH, windowW, windowH, logicalW,
                    logicalH, letterbox);
    target.tfinger.x = x / logicalW;
    target.tfinger.y = y / logicalH;
    if (source->type == SDL_EVENT_FINGER_MOTION) {
      // Deltas share the normalized basis of x/y and must use the same
      // transform, otherwise drifts across a letterboxed Novel frame.
      target.tfinger.dx = source->tfinger.dx * windowW * sx / logicalW;
      target.tfinger.dy = source->tfinger.dy * windowH * sy / logicalH;
    }
    break;
  }
  default:
    break;
  }
  return true;
}

// Settings persistence performs a durable atomic write (FlushFileBuffers /
// fsync). Coalesce bursts - e.g. dragging a volume slider or toggling
// fullscreen with Alt+Enter - into one write on a serialized worker. WASM has
// no pthreads, so it keeps the original synchronous behavior.
class SettingsSaveQueue final {
public:
  using Clock = std::chrono::steady_clock;

  ~SettingsSaveQueue() {
    flush();
#if !defined(__EMSCRIPTEN__)
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable())
      worker_.join();
#endif
  }

  void schedule(const std::string &path, const EngineSettings &value) {
    if (path.empty())
      return;
#if defined(__EMSCRIPTEN__)
    pending_[path] = value;
    deadline_ = Clock::now() + std::chrono::milliseconds(350);
#else
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!worker_.joinable())
        worker_ = std::thread(&SettingsSaveQueue::run, this);
      pending_[path] = value; // Last value wins; no FIFO backlog.
      deadline_ = Clock::now() + std::chrono::milliseconds(500);
    }
    cv_.notify_one();
#endif
  }

  void pump() {
#if defined(__EMSCRIPTEN__)
    if (pending_.empty() || Clock::now() < deadline_)
      return;
    flush();
#endif
  }

  void flush() {
#if defined(__EMSCRIPTEN__)
    auto batch = std::move(pending_);
    pending_.clear();
    for (const auto &[path, value] : batch) {
      try {
        value.save(path);
      } catch (const std::exception &error) {
        SDL_LogWarn(LogConfig, "Deferred settings save failed: %s",
                    error.what());
      } catch (...) {
        SDL_LogWarn(LogConfig, "Deferred settings save failed");
      }
    }
#else
    std::unique_lock<std::mutex> lock(mutex_);
    if (pending_.empty() && !writing_)
      return;
    deadline_ = Clock::now();
    cv_.notify_one();
    idle_.wait(lock, [this] { return pending_.empty() && !writing_; });
#endif
  }

private:
#if defined(__EMSCRIPTEN__)
  std::map<std::string, EngineSettings> pending_;
  Clock::time_point deadline_{};
#else
  void run() {
    for (;;) {
      std::string path;
      EngineSettings value;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        // Wait for work first, then wait until the debounce deadline. An
        // untimed predicate wait would sleep past the deadline forever
        // because schedule() notifies only when it enqueues.
        cv_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
        if (stopping_ && pending_.empty())
          return;
        const auto target = deadline_;
        cv_.wait_until(lock, target, [this, target] {
          return stopping_ || pending_.empty() || deadline_ != target;
        });
        if (pending_.empty())
          continue;
        // A newer schedule moved the deadline: recompute it.
        if (!stopping_ && deadline_ != target)
          continue;
        auto it = pending_.begin();
        path = it->first;
        value = std::move(it->second);
        pending_.erase(it);
        writing_ = true;
      }
      try {
        value.save(path);
      } catch (const std::exception &error) {
        SDL_LogWarn(LogConfig, "Deferred settings save failed: %s",
                    error.what());
      } catch (...) {
        SDL_LogWarn(LogConfig, "Deferred settings save failed");
      }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        writing_ = false;
      }
      idle_.notify_all();
    }
  }

  std::mutex mutex_;
  std::condition_variable cv_, idle_;
  std::map<std::string, EngineSettings> pending_;
  std::thread worker_;
  Clock::time_point deadline_{};
  bool stopping_ = false;
  bool writing_ = false;
#endif
};

SettingsSaveQueue &settingsSaveQueue() {
  static SettingsSaveQueue queue;
  return queue;
}

#if !defined(__EMSCRIPTEN__)
void installNativePrefetchFor(Runtime &runtime,
                              const std::shared_ptr<AssetProvider> &assets) {
  if (!assets)
    return;
  auto seeds = assets->assetIds();
  if (seeds.size() > 64)
    seeds.resize(64);
  std::weak_ptr<AssetProvider> weakAssets = assets;
  runtime.installNativePrefetch(
      seeds, [weakAssets](const Prefetch::NodeId &id) {
        if (auto provider = weakAssets.lock())
          provider->prefetchSurface(id);
      });
}
#endif

std::string sanitizeDisplayTitle(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  bool previousSpace = true;
  for (unsigned char ch : input) {
    if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
      if (!previousSpace) {
        out.push_back(' ');
        previousSpace = true;
      }
      continue;
    }
    if (ch < 0x20 || ch == 0x7F)
      continue;
    out.push_back(static_cast<char>(ch));
    previousSpace = false;
  }
  while (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

std::string toLowerAscii(std::string_view input) {
  std::string out(input);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return out;
}

bool isGenericGameSubfolder(std::string_view segment) {
  const std::string lower = toLowerAscii(segment);
  return lower == "game" || lower == "files" || lower == "data" ||
         lower == "usrdir" || lower == "kineticdata" ||
         lower == "game-assets" || lower == "assets" || lower == "disc1" ||
         lower == "disc2" || lower == "cd1" || lower == "cd2" ||
         lower == "dvd";
}

// Window icons are decoded from the same neutral RGBA path as every other
// engine image: ICO/PNG/BMP are handled by MediaDecoder, never by port code.
SurfacePtr decodeIconFile(const std::filesystem::path &path) {
  std::error_code error;
  if (path.empty() || !std::filesystem::is_regular_file(path, error) || error)
    return {};
  Filesystem::InputFile file(path, std::ios::binary);
  const std::vector<Uint8> bytes((std::istreambuf_iterator<char>(file)),
                                 std::istreambuf_iterator<char>());
  if (bytes.empty())
    return {};
  if (bytes.size() > 2 && bytes[0] == 'M' && bytes[1] == 'Z') {
    const auto icon = extractPeIcon(bytes);
    if (!icon.empty())
      return MediaDecoder::decodePicture(icon);
  }
  return AssetProvider::decodePictureBytes(bytes);
}

// SDL_SetWindowIcon picks an alternate representation for high-DPI displays;
// keep the optional "<name>-64.png" companion in the same engine asset dir.
void addHighDpiIcon(const SurfacePtr &icon, const std::filesystem::path &path) {
  if (!icon || path.empty())
    return;
  std::filesystem::path alternate = path;
  alternate.replace_extension();
  alternate += "-64.png";
  try {
    const SurfacePtr scaled = decodeIconFile(alternate);
    if (scaled)
      SDL_AddSurfaceAlternateImage(icon.get(), scaled.get());
  } catch (const std::exception &error) {
    SDL_LogDebug(LogCore, "High-DPI window icon %s: %s",
                 alternate.string().c_str(), error.what());
  }
}

std::string resolveGameTitle(const Runtime &runtime,
                             const std::string &explicitTitle,
                             const std::string &runtimeTitle,
                             const std::string &optionTitle) {
  if (!explicitTitle.empty())
    return explicitTitle;
  if (!runtimeTitle.empty())
    return runtimeTitle;
  if (!optionTitle.empty() &&
      (runtime.hasGenericRuntimeName() || runtime.name.empty()))
    return optionTitle;
  return sanitizeDisplayTitle(runtime.name);
}

std::string composeWindowTitle(const std::string &base,
                               const std::string &subtitle) {
  if (subtitle.empty())
    return base;
  if (base.empty())
    return subtitle;
  return base + " \xE2\x80\x94 " + subtitle;
}
} // namespace

std::vector<Uint8> extractPeIcon(const std::vector<Uint8> &bytes) {
  const auto u16 = [&](std::size_t p) -> std::uint16_t {
    return std::uint16_t(bytes[p] | (std::uint16_t(bytes[p + 1]) << 8));
  };
  const auto u32 = [&](std::size_t p) -> std::uint32_t {
    return std::uint32_t(bytes[p]) | (std::uint32_t(bytes[p + 1]) << 8) |
           (std::uint32_t(bytes[p + 2]) << 16) |
           (std::uint32_t(bytes[p + 3]) << 24);
  };
  if (bytes.size() < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z')
    return {};
  const std::size_t pe = u32(0x3c);
  if (pe + 24 > bytes.size() || std::memcmp(bytes.data() + pe, "PE\0\0", 4))
    return {};
  const int sectionCount = u16(pe + 6);
  const std::size_t optionalSize = u16(pe + 20);
  const std::size_t optional = pe + 24;
  const std::uint16_t magic = u16(optional);
  const std::size_t directories =
      magic == 0x20bu ? 112u : (magic == 0x10bu ? 96u : 0u);
  if (!directories || optional + directories + 24 > bytes.size())
    return {};
  const std::uint32_t resourceRva = u32(optional + directories + 16);
  const std::uint32_t resourceSize = u32(optional + directories + 20);
  if (!resourceRva || !resourceSize || sectionCount <= 0 ||
      sectionCount > 96)
    return {};

  const std::size_t sections = optional + optionalSize;
  if (sections + std::size_t(sectionCount) * 40 > bytes.size())
    return {};
  const auto rvaToOffset = [&](std::uint32_t rva) -> std::size_t {
    for (int i = 0; i < sectionCount; ++i) {
      const std::size_t header = sections + std::size_t(i) * 40;
      const std::uint32_t virtualSize = u32(header + 8);
      const std::uint32_t virtualAddress = u32(header + 12);
      const std::uint32_t rawSize = u32(header + 16);
      const std::uint32_t rawPointer = u32(header + 20);
      const std::uint64_t span = std::max(virtualSize, rawSize);
      if (rva >= virtualAddress && std::uint64_t(rva - virtualAddress) < span) {
        const std::uint64_t at =
            std::uint64_t(rawPointer) + (rva - virtualAddress);
        if (at + 16 <= bytes.size())
          return static_cast<std::size_t>(at);
      }
    }
    return 0;
  };

  const std::size_t root = rvaToOffset(resourceRva);
  if (!root || root + 16 > bytes.size())
    return {};
  const auto findEntry = [&](std::size_t directory,
                             std::uint32_t wanted) -> std::size_t {
    const std::size_t count = u16(directory + 12) + u16(directory + 14);
    if (directory + 16 + count * 16 > bytes.size())
      return 0;
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t entry = directory + 16 + i * 16;
      if (u32(entry) & 0x80000000u)
        continue; // string-named resource, not an RT id
      if (u32(entry) == wanted)
        return entry;
    }
    return 0;
  };
  const auto firstData = [&](std::size_t directory)
      -> std::pair<std::uint32_t, std::uint32_t> {
    if (u16(directory + 12) + u16(directory + 14) == 0 ||
        directory + 32 > bytes.size())
      return {};
    // OffsetToData points to an IMAGE_RESOURCE_DATA_ENTRY relative to the
    // resource section, not to the data itself.
    const std::size_t dataEntry =
        root + (u32(directory + 20) & 0x7fffffffu);
    if (dataEntry + 8 > bytes.size())
      return {};
    return {u32(dataEntry), u32(dataEntry + 4)};
  };

  const std::size_t groupId = findEntry(root, 14); // RT_GROUP_ICON
  if (!groupId) {
    // Some installers keep RT_ICON images but drop RT_GROUP_ICON. Recover the
    // first image directly from its DIB header.
    const std::size_t iconIdEntry = findEntry(root, 3);
    if (!iconIdEntry)
      return {};
    const std::size_t iconDir = root + (u32(iconIdEntry + 4) & 0x7fffffffu);
    const std::size_t count = u16(iconDir + 12) + u16(iconDir + 14);
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t entry = iconDir + 16 + i * 16;
      if (u32(entry) & 0x80000000u || !u32(entry))
        continue;
      const std::size_t language =
          root + (u32(entry + 4) & 0x7fffffffu);
      const auto data = firstData(language);
      const std::size_t offset = rvaToOffset(data.first);
      if (!offset || data.second < 40 ||
          offset + data.second > bytes.size())
        continue;
      const std::uint32_t width = u32(offset + 4);
      const std::uint32_t height = u32(offset + 8) / 2;
      const std::uint16_t planes = u16(offset + 12);
      const std::uint16_t bitCount = u16(offset + 14);
      if (!width || !height || width > 256 || height > 256)
        continue;
      std::vector<Uint8> ico(22, 0);
      ico[2] = 1;
      ico[4] = 1;
      ico[6] = static_cast<Uint8>(width);
      ico[7] = static_cast<Uint8>(height);
      ico[10] = static_cast<Uint8>(planes & 0xffu);
      ico[11] = static_cast<Uint8>(planes >> 8);
      ico[12] = static_cast<Uint8>(bitCount & 0xffu);
      ico[13] = static_cast<Uint8>(bitCount >> 8);
      for (int shift = 0; shift < 32; shift += 8)
        ico[14 + shift / 8] = static_cast<Uint8>(data.second >> shift);
      ico[18] = 22;
      ico.insert(ico.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                 bytes.begin() +
                     static_cast<std::ptrdiff_t>(offset + data.second));
      return ico;
    }
    return {};
  }
  const std::size_t groupDir = root + (u32(groupId + 4) & 0x7fffffffu);
  if (groupDir + 32 > bytes.size())
    return {};
  // The group id entry points at a language directory, not directly at data.
  std::size_t groupLanguage = groupDir;
  if (groupDir + 32 <= bytes.size() &&
      (u32(groupDir + 20) & 0x80000000u))
    groupLanguage = root + (u32(groupDir + 20) & 0x7fffffffu);
  const auto groupData = firstData(groupLanguage);
  const std::size_t groupOffset = rvaToOffset(groupData.first);
  if (!groupOffset || groupData.second < 6 ||
      groupOffset + groupData.second > bytes.size() ||
      u16(groupOffset + 2) != 1)
    return {};
  const std::size_t imageCount = u16(groupOffset + 4);
  if (!imageCount || imageCount > 64 ||
      groupOffset + 6 + imageCount * 14 > bytes.size())
    return {};

  std::size_t bestEntry = groupOffset + 6;
  unsigned bestWidth = 0;
  for (std::size_t i = 0; i < imageCount; ++i) {
    const std::size_t entry = groupOffset + 6 + i * 14;
    const unsigned width = bytes[entry] ? bytes[entry] : 256u;
    if (width > bestWidth) {
      bestWidth = width;
      bestEntry = entry;
    }
  }
  const std::uint16_t iconId = u16(bestEntry + 12);
  const std::size_t iconIdEntry = findEntry(root, 3); // RT_ICON
  if (!iconIdEntry)
    return {};
  const std::size_t iconDir = root + (u32(iconIdEntry + 4) & 0x7fffffffu);
  const std::size_t iconIdResource = findEntry(iconDir, iconId);
  if (!iconIdResource)
    return {};
  const std::size_t iconLanguage =
      root + (u32(iconIdResource + 4) & 0x7fffffffu);
  const auto iconData = firstData(iconLanguage);
  const std::size_t iconOffset = rvaToOffset(iconData.first);
  if (!iconOffset || !iconData.second ||
      iconOffset + iconData.second > bytes.size())
    return {};

  std::vector<Uint8> ico;
  ico.reserve(std::size_t(6 + 16) + iconData.second);
  ico.push_back(0);
  ico.push_back(0);
  ico.push_back(1);
  ico.push_back(0);
  ico.push_back(static_cast<Uint8>(imageCount));
  ico.push_back(0);
  ico.push_back(bytes[bestEntry]);
  ico.push_back(bytes[bestEntry + 1]);
  ico.push_back(bytes[bestEntry + 2]);
  ico.push_back(0);
  const std::uint16_t planes = u16(bestEntry + 4);
  const std::uint16_t bitCount = u16(bestEntry + 6);
  ico.push_back(static_cast<Uint8>(planes & 0xffu));
  ico.push_back(static_cast<Uint8>(planes >> 8));
  ico.push_back(static_cast<Uint8>(bitCount & 0xffu));
  ico.push_back(static_cast<Uint8>(bitCount >> 8));
  for (int shift = 0; shift < 32; shift += 8)
    ico.push_back(static_cast<Uint8>(iconData.second >> shift));
  const std::uint32_t directoryOffset = 22;
  for (int shift = 0; shift < 32; shift += 8)
    ico.push_back(static_cast<Uint8>(directoryOffset >> shift));
  ico.insert(ico.end(), bytes.begin() + static_cast<std::ptrdiff_t>(iconOffset),
             bytes.begin() +
                 static_cast<std::ptrdiff_t>(iconOffset + iconData.second));
  return ico;
}

std::string gameTitleFromPath(std::string_view path) {
  if (path.empty() || path.find("://") != std::string_view::npos)
    return {};
  std::vector<std::string> segments;
  std::size_t pos = 0;
  while (pos < path.size()) {
    while (pos < path.size() && (path[pos] == '/' || path[pos] == '\\'))
      ++pos;
    if (pos >= path.size())
      break;
    std::size_t end = pos;
    while (end < path.size() && path[end] != '/' && path[end] != '\\')
      ++end;
    std::string_view seg = path.substr(pos, end - pos);
    if (seg != ".")
      segments.emplace_back(seg);
    pos = end;
  }
  if (segments.empty())
    return {};
  std::string &leaf = segments.back();
  const std::size_t dot = leaf.rfind('.');
  if (dot != std::string::npos && dot > 0) {
    const std::string ext = toLowerAscii(std::string_view(leaf).substr(dot));
    if (ext == ".iso" || ext == ".bin" || ext == ".img")
      leaf.erase(dot);
  }
  while (segments.size() > 1 && isGenericGameSubfolder(segments.back()))
    segments.pop_back();
  const std::string candidate = sanitizeDisplayTitle(segments.back());
  if (candidate.empty() || candidate == "." || candidate == ".." ||
      candidate == "<virtual>" ||
      (candidate.size() == 2 &&
       std::isalpha(static_cast<unsigned char>(candidate[0])) &&
       candidate[1] == ':'))
    return {};
  return candidate;
}

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
std::vector<DebugNode> Engine::debugNodes() {
  auto custom = runtime.debugNodes();
  if (!custom.empty())
    return custom;
  auto &manager = GetVNManagerRuntime(*this);
  std::vector<DebugNode> result;
  for (int id : manager.getNodeIds()) {
    const auto &node = manager.getScriptNode(id);
    DebugNode item{std::to_string(id), node.name, {}};
    for (const auto &asset : {node.backgroundAsset, node.characterAsset})
      if (!asset.empty())
        item.assets.push_back(asset);
    for (const auto &cue : node.timeline.cues)
      if ((cue.type == CueType::Video || cue.type == CueType::Audio) &&
          !cue.value.empty())
        item.assets.push_back(cue.value);
    result.push_back(std::move(item));
  }
  return result;
}

void Engine::debugJumpToNode(const std::string &id) {
  if (runtime.GetState() != GameState::Gameplay && !runtime.hasCustomKtrf())
    throw std::logic_error("Start gameplay before jumping to a node");
  if (settingsMenu->isOpen())
    throw std::logic_error("Close engine settings before jumping to a node");
  if (!runtime.debugNodes().empty()) {
    runtime.debugJumpToNode(id);
  } else {
    int number = -1;
    const auto parsed =
        std::from_chars(id.data(), id.data() + id.size(), number);
    if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size())
      throw std::invalid_argument("Invalid script node ID");
    GetVNManagerRuntime(*this).debugJumpToNode(number);
  }
  resetNodeClock();
}

void Engine::debugRestartScene() {
  if (settingsMenu->isOpen())
    throw std::logic_error("Close engine settings before restarting the scene");
  if (!runtime.debugNode().empty()) {
    runtime.debugRestartScene();
  } else {
    auto &manager = GetVNManagerRuntime(*this);
    const int current = manager.getCurrentNodeId();
    if (current < 0 || manager.isFinished())
      throw std::logic_error("There is no active scene to restart");
    manager.debugJumpToNode(current);
  }
  resetNodeClock();
}

void Engine::debugAdvanceScene(double seconds) {
  if (!std::isfinite(seconds) || seconds <= 0 || seconds > 60)
    throw std::invalid_argument("Scene step must be within 0..60 seconds");
  if (runtime.advanceStoryTime(seconds)) {
    frameClock.reset();
    return;
  }
  if (!timeline->isPlaying())
    throw std::logic_error("The active scene has no time-based timeline");
  timeline->setPaused(false);
  timeline->update(seconds);
  runtime.update();
  timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
  frameClock.reset();
}

void Engine::debugAdvanceEvent() {
  if (!runtime.handleAdvanceAction()) {
    auto &manager = GetVNManagerRuntime(*this);
    if (manager.getCurrentNodeId() >= 0 && !manager.isFinished())
      manager.advance();
    else if (!runtime.advanceStoryTime(1.0 / 24.0))
      throw std::logic_error("The active runtime cannot advance an event");
  }
  frameClock.reset();
}

void Engine::loadKtrf(const std::string &path) {
  if (settingsMenu->isOpen())
    throw std::logic_error("Close engine settings before loading KTRF");
  if (runtime.hasCustomKtrf()) {
    runtime.loadKtrf(path);
  } else {
    if (!runtime.debugNodes().empty())
      throw std::logic_error(
          "This game's native scripts do not use the VN KTRF profile");
    if (runtime.GetState() != GameState::Gameplay)
      throw std::logic_error("Start gameplay before loading KTRF");
    GetVNManagerRuntime(*this).loadKtrf(path);
  }
  debug->invalidateNodeInventory();
  SDL_LogInfo(LogCore, "Loaded KTRF: %s", path.c_str());
}

void Engine::dumpKtrf(const std::string &path) {
  if (runtime.hasCustomKtrf())
    runtime.dumpKtrf(path);
  else {
    if (!runtime.debugNodes().empty())
      throw std::logic_error(
          "This game's native scripts do not use the VN KTRF profile");
    GetVNManagerRuntime(*this).dumpKtrf(path);
  }
  SDL_LogInfo(LogCore, "Dumped KTRF: %s", path.c_str());
}
#endif

std::string EngineOptions::assetOverlayDirectory() const {
  if (assetOverlaySpecified)
    return assetOverlayPath;
  if (!assetOverlayPath.empty())
    return assetOverlayPath;
  if (!settings.assetOverlayName.empty()) {
    const auto &overlays = settings.assetOverlays;
    auto i = overlays.find(settings.assetOverlayName);
    std::error_code dirEc;
    if (i != overlays.end() && !i->second.empty() &&
        std::filesystem::is_directory(i->second, dirEc) && !dirEc)
      return i->second;
    // Persisted absolute path no longer exists: resolve by name through the
    // standard overlay folder search.
    auto found = findAssetOverlayDirectory(settings.assetOverlayName);
    if (!found.empty())
      return found.string();
    return {};
  }
  if (!settings.assetOverlayPath.empty())
    return settings.assetOverlayPath;
  if (!settingsPath.empty() && std::filesystem::exists(settingsPath)) {
    auto loaded = EngineSettings::load(settingsPath).assetOverlayPath;
    if (!loaded.empty())
      return loaded;
  }
  return findAssetOverlayDirectory().string();
}
SDLSession::SDLSession(const Runtime &runtime, std::string_view appName) {
  Kotonoha::DisableMetalDebugEnvironment();
#if defined(KOTONOHA_DISTRIBUTION_BUILD)
  SDL_SetLogPriorities(SDL_LOG_PRIORITY_ERROR);
#endif
  SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
  SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
  const std::string metadataName =
      appName.empty() ? runtime.name : std::string(appName);
  if (!SDL_SetAppMetadata(metadataName.c_str(), runtime.version.c_str(),
                          runtime.identify.c_str()) ||
      !SDL_Init(SDL_INIT_AUDIO | SDL_INIT_VIDEO | SDL_INIT_EVENTS |
                SDL_INIT_GAMEPAD))
    throw std::runtime_error(SDL_GetError());
  int count = 0;
  SDLMemoryPtr<SDL_JoystickID> ids{SDL_GetGamepads(&count)};
  for (int i = 0; ids && i < count; ++i)
    openGamepad(ids.get()[i]);
}
void SDLSession::openGamepad(SDL_JoystickID id) {
  if (gamepads.count(id))
    return;
  GamepadPtr gamepad{SDL_OpenGamepad(id)};
  if (gamepad)
    gamepads.emplace(id, std::move(gamepad));
  else
    SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "Cannot open gamepad: %s",
                SDL_GetError());
}
void SDLSession::deviceEvent(EventRef event) {
  if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    openGamepad(event.gdevice.which);
  else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    gamepads.erase(event.gdevice.which);
  else if (event.type == SDL_EVENT_JOYSTICK_ADDED &&
           SDL_IsGamepad(event.jdevice.which))
    openGamepad(event.jdevice.which);
  else if (event.type == SDL_EVENT_JOYSTICK_REMOVED)
    gamepads.erase(event.jdevice.which);
}
SDLSession::~SDLSession() {
  gamepads.clear();
  // Do not call SDL_Quit() here: SDL3 callback apps tear down SDL after
  // SDL_AppQuit(), and calling SDL_Quit() when returning from a game to
  // KotonohaLauncher inside SDL_AppIterate destroys active UIKit/Cocoa state.
}

Engine::Engine(Runtime &run, EngineOptions options)
    : runtime(run), optionGameTitle(sanitizeDisplayTitle(options.gameTitle)),
      runtimeGameTitle(sanitizeDisplayTitle(run.gameTitle())),
      activeGameTitle(resolveGameTitle(run, explicitGameTitle, runtimeGameTitle,
                                       optionGameTitle)),
      activeWindowTitle(composeWindowTitle(activeGameTitle, windowSubtitle)),
      explicitWindowIconPath(options.windowIconPath), log(options.logPath),
      session(runtime, activeGameTitle),
      assets(options.assets ? std::move(options.assets)
                            : std::make_shared<FileSystemAssetProvider>()),
      settings(options.settings), settingsPath(options.settingsPath) {
#ifdef __EMSCRIPTEN__
  SDL_SetLogOutputFunction(browserLogOutput, nullptr);
#else
  installNativePrefetchFor(runtime, assets);
#endif
  if (!options.subtitleStylePath.empty())
    subtitleStyle = AssStyle::load(options.subtitleStylePath);
  if (settingsPath.empty() && options.persistSettings)
    settingsPath = EngineSettings::defaultPath(runtime.identify);
  std::error_code existsEc;
  const bool storedSettings = !settingsPath.empty() &&
                              std::filesystem::exists(settingsPath, existsEc) &&
                              !existsEc;
  settingsLoadedFromDisk = storedSettings;
  if (storedSettings)
    settings = EngineSettings::load(settingsPath, settings);
  // A fresh window follows the game viewport aspect (default height kept).
  const SDL_Point view = runtime.viewport();
  if (view.x <= 0 || view.y <= 0)
    throw std::invalid_argument("Runtime viewport must be positive");
  const EngineSettings defaults;
  if (!storedSettings && settings.width == defaults.width &&
      settings.height == defaults.height)
    settings.width = static_cast<int>(
        std::lround(static_cast<double>(settings.height) * view.x / view.y));
  if (!options.rendererOverride.empty())
    settings.renderer = options.rendererOverride;
  {
    std::string lowerRenderer = settings.renderer;
    std::transform(lowerRenderer.begin(), lowerRenderer.end(),
                   lowerRenderer.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (lowerRenderer == "auto" || lowerRenderer == "automatic" ||
        lowerRenderer == "default") {
      settings.renderer.clear();
    } else {
      settings.renderer = lowerRenderer;
    }
  }
#if defined(__APPLE__)
  if (settings.metalHud || Kotonoha::MetalHudEnvEnabled()) {
    settings.metalHud = true;
    Kotonoha::ApplyMetalHudEnvironment(true);
  } else {
    Kotonoha::ApplyMetalHudEnvironment(false);
  }
#endif
#if KOTONOHA_ENABLE_UPSCALER
  if (options.upscalerBackendOverride.has_value()) {
    settings.upscaling.backend = *options.upscalerBackendOverride;
    if (settings.upscaling.backend == UpscaleBackend::None &&
        !options.upscalerFactorOverride.has_value())
      settings.upscaling.factor = 1.0f;
  }
  if (options.upscalerPresetOverride.has_value()) {
    settings.upscaling.preset = *options.upscalerPresetOverride;
    settings.upscaling.shaderFiles.clear();
  }
  if (options.upscalerFactorOverride.has_value())
    settings.upscaling.factor = *options.upscalerFactorOverride;
#endif
  settings.validate();
#if !KOTONOHA_ENABLE_UPSCALER
  // A build without this module never inherits a saved backend/preset.
  settings.upscaling = {};
  settings.upscaling.backend = UpscaleBackend::None;
#endif
  if (options.translationPath.empty()) {
    if (!settings.translationPath.empty())
      options.translationPath = settings.translationPath;
    else if (const char *path = SDL_getenv("KOTONOHA_TRANSLATION"))
      options.translationPath = path;
  }
  if (!options.translationPath.empty())
    translation.load(options.translationPath);
  SDL_WindowFlags graphicsFlags = 0;
#if KOTONOHA_ENABLE_UPSCALER
  if (isMobilePlatform() && settings.upscaling.backend == UpscaleBackend::MPV &&
      options.rendererOverride.empty())
    settings.renderer = "opengles2";
#endif
  if (settings.renderer == "opengles2") {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    graphicsFlags = SDL_WINDOW_OPENGL;
  } else if (settings.renderer == "opengl") {
    graphicsFlags = SDL_WINDOW_OPENGL;
  }
  window.reset(SDL_CreateWindow(
      activeWindowTitle.c_str(), settings.width, settings.height,
      (settings.resizable ? SDL_WINDOW_RESIZABLE : 0) |
          SDL_WINDOW_HIGH_PIXEL_DENSITY | graphicsFlags));
  if (!window)
    throw std::runtime_error(SDL_GetError());
  {
    int windowWidth = 0, windowHeight = 0;
    SDL_GetWindowSize(window.get(), &windowWidth, &windowHeight);
    SDL_LogInfo(LogCore, "Game window created: settings=%dx%d actual=%dx%d",
                settings.width, settings.height, windowWidth, windowHeight);
  }
  applyWindowIcon();
  // A real game launch must be visible and in front, even when the host is a
  // managed launcher (JNI / P/Invoke / native hub) with other windows open.
  SDL_SetWindowFocusable(window.get(), true);
  SDL_ShowWindow(window.get());
  SDL_RaiseWindow(window.get());
  // Keep Metal's validation layer off unless explicitly requested. Probe the
  // environment before choosing: a translated macOS process (Rosetta) or an
  // active Metal debug/capture session cannot drive Metal safely, so fall
  // back to OpenGL. Otherwise try the default (Metal) renderer and retry with
  // OpenGL if creation fails.
  Kotonoha::DisableGpuDebugByDefault();
  // Renderer choice is never forced by the engine: it comes from the UI,
  // --renderer argument or SDL_RENDER_DRIVER environment variable. Only a
  // failed creation falls back to OpenGL on macOS.
  const char *rendererName =
      settings.renderer.empty() ? nullptr : settings.renderer.c_str();
  renderer.reset(SDL_CreateRenderer(window.get(), rendererName));
  if (!renderer && std::string(SDL_GetPlatform()) == "Mac OS X") {
    SDL_LogWarn(LogCore,
                "Renderer '%s' could not be created (%s); retrying with opengl",
                rendererName ? rendererName : "auto", SDL_GetError());
    renderer.reset(SDL_CreateRenderer(window.get(), "opengl"));
  }
  if (!renderer && rendererName != nullptr) {
    SDL_LogWarn(LogCore,
                "Requested renderer '%s' could not be created (%s); falling "
                "back to automatic",
                rendererName, SDL_GetError());
    renderer.reset(SDL_CreateRenderer(window.get(), nullptr));
  }
  if (!renderer ||
      !SDL_SetRenderLogicalPresentation(renderer.get(), view.x, view.y,
                                        runtime.novelLogicalPresentation()))
    throw std::runtime_error(SDL_GetError());
  SDL_LogInfo(LogCore,
              "Active video renderer: %s (requested: %s, metalHud: %s)",
              SDL_GetRendererName(renderer.get())
                  ? SDL_GetRendererName(renderer.get())
                  : "unknown",
              settings.renderer.empty() ? "auto" : settings.renderer.c_str(),
              settings.metalHud ? "on" : "off");
  upscaler = std::make_unique<Upscaling>(*renderer);
#ifdef __EMSCRIPTEN__
  const char *activeRenderer = SDL_GetRendererName(renderer.get());
  if (options.recoverWebGL && activeRenderer &&
      std::string_view(activeRenderer) == "opengles2") {
    webGLGeneration = EM_ASM_INT({
      const canvas = Module["canvas"];
      if (!canvas) return 0;
      let context = Module["kotonohaWebGLContext"];
      if (!context) {
        context = Module["kotonohaWebGLContext"] = {};
        context.generation = 0;
        canvas.addEventListener("webglcontextlost", event => {
          event.preventDefault();
          context.lost = true;
        });
        canvas.addEventListener("webglcontextrestored", () => {
          context.lost = false;
          ++context.generation;
        });
      }
      return context.generation;
    });
  }
#endif
  {
    int displayCount = 0;
    SDLArrayPtr<SDL_DisplayID> displays(SDL_GetDisplays(&displayCount));
    if (displays && displayCount > 0 &&
        (settings.display < 0 || settings.display >= displayCount)) {
      SDL_LogWarn(LogCore,
                  "Configured display %d is unavailable (%d available); "
                  "falling back to display 1",
                  settings.display + 1, displayCount);
      settings.display = 0;
    }
  }
  applyWindowSettings(settings);
  if (!upscaler->supports(settings.upscaling.backend)) {
    SDL_LogWarn(LogUpscaler, "%s is unavailable on the %s renderer; using Auto",
                UpscaleBackendName(settings.upscaling.backend),
                SDL_GetRendererName(renderer.get()));
    settings.upscaling.backend = UpscaleBackend::Auto;
  }
  upscaler->configure(settings.upscaling);
  audio.setMasterVolume(settings.masterVolume);
  audio.setMasterMuted(settings.masterMuted);
  for (int category : {LogCore, LogConfig, LogMedia, LogUpscaler, LogUI})
#if defined(KOTONOHA_DISTRIBUTION_BUILD)
    SDL_SetLogPriority(category, SDL_LOG_PRIORITY_ERROR);
#else
    SDL_SetLogPriority(category, settings.logPriority);
#endif
  settingsMenu = std::make_unique<SettingsMenu>(*this);
  ui = std::make_unique<UI>(settings.fontPath);
  ui->setTranslation(&translation);
  vnUI = std::make_unique<UI>(
      settings.vnFontPath.empty() ? settings.fontPath : settings.vnFontPath);
  audio.setUserVolumes(settings.channelVolumes);
  timeline = std::make_unique<TimelinePlayer>(*this);
  forcedSubtitles =
      std::make_unique<ForcedSubtitleRenderer>(*this, options.forcedSubtitlesPath);
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  debug = std::make_unique<DebugOverlay>(*this);
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
  dubbing = std::make_unique<DubbingOverlay>(*this);
#endif
  configureRenderSpace(RenderSpace::Novel);
  // The engine owns the shared startup splash: show it before any port hook
  // runs, then perform the port's real init exactly once when it completes.
  runtime.beginEngineSplash(*this);
  if (options.skipEngineSplash || !options.dumpTranslationPath.empty())
    runtime.finishEngineSplash();
  // Ports may override init() and skip Runtime::init(); install the shared
  // prefetch graph at the engine level so every game gets the same routes.
  runtime.installPrefetch();
  refreshGameTitle();
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  if (!options.dumpTranslationPath.empty()) {
    dumpTranslation(options.dumpTranslationPath);
    translationDumpComplete = true;
  }
#if KOTONOHA_ENABLE_MCP
  if (options.enableMCP) {
    if (options.mcpPort > 0)
      mcp = std::make_unique<MCPServer>(*this, options.mcpFileRoot,
                                        options.mcpPort);
    else
      mcp = std::make_unique<MCPServer>(*this, options.mcpFileRoot);
  }
#endif
#endif // !KOTONOHA_DISTRIBUTION_BUILD
  frameClock.reset();
  SDL_LogInfo(LogCore, "Engine started (%s renderer)",
              SDL_GetRendererName(renderer.get()));
}

void Engine::applyWindowIcon() {
  if (!window)
    return;
  const WindowIcon requested = runtime.windowIcon();
  // Refreshing the window title must not re-read and re-decode the same icon
  // every time. Only a changed source (or an explicit override) re-installs it.
  const std::string iconKey =
      explicitWindowIconPath.string() + '\n' + requested.assetId + '\n' +
      requested.path.string();
  if (!appliedIconKey.empty() && appliedIconKey == iconKey)
    return;
  SurfacePtr icon;
  // A launcher or --window-icon wins over every game/engine default.
  if (!explicitWindowIconPath.empty()) {
    try {
      icon = decodeIconFile(explicitWindowIconPath);
      addHighDpiIcon(icon, explicitWindowIconPath);
    } catch (const std::exception &error) {
      SDL_LogWarn(LogCore, "Window icon %s: %s",
                  explicitWindowIconPath.string().c_str(), error.what());
    }
  }
  if (!requested.assetId.empty()) {
    try {
      icon = assets->loadSurface(requested.assetId);
    } catch (const std::exception &error) {
      SDL_LogWarn(LogCore, "Window icon asset '%s': %s",
                  requested.assetId.c_str(), error.what());
    }
  }
  if (!icon && !requested.path.empty()) {
    try {
      icon = decodeIconFile(requested.path);
      addHighDpiIcon(icon, requested.path);
    } catch (const std::exception &error) {
      SDL_LogWarn(LogCore, "Window icon %s: %s",
                  requested.path.string().c_str(), error.what());
    }
  }
  if (!icon) {
    // Final fallback: the shared engine brand icon. Never abort a game launch
    // over a missing decorative asset.
    if (const auto fallback = FileResolver::findEngineAsset("icon.png")) {
      try {
        icon = decodeIconFile(*fallback);
        addHighDpiIcon(icon, *fallback);
      } catch (const std::exception &error) {
        SDL_LogWarn(LogCore, "Engine window icon %s: %s",
                    fallback->string().c_str(), error.what());
      }
    }
  }
  if (!icon) {
    SDL_LogWarn(LogCore, "No window icon found for %s", activeGameTitle.c_str());
    return;
  }
  // SDL3 copies the surface into the window, so the local handle can die.
  appliedIconKey = iconKey;
  if (!SDL_SetWindowIcon(window.get(), icon.get()))
    SDL_LogWarn(LogCore, "SDL_SetWindowIcon failed: %s", SDL_GetError());
  else
    SDL_LogInfo(LogCore, "Window icon set for %s", activeGameTitle.c_str());
}

bool Engine::setWindowIcon(const std::string &assetId) {
  if (!window || assetId.empty())
    return false;
  try {
    const SurfacePtr icon = assets->loadSurface(assetId);
    if (!icon)
      return false;
    if (!SDL_SetWindowIcon(window.get(), icon.get())) {
      SDL_LogWarn(LogCore, "SDL_SetWindowIcon failed: %s", SDL_GetError());
      return false;
    }
    return true;
  } catch (const std::exception &error) {
    SDL_LogWarn(LogCore, "Window icon asset '%s': %s", assetId.c_str(),
                error.what());
    return false;
  }
}

Engine::~Engine() {
  // The runtime or launcher may retain a shared_ptr to this asset provider.
  // Drop its renderer-owned textures while SDL_Renderer is still live; member
  // destruction alone cannot guarantee this with shared ownership.
  if (assets)
    assets->clearCache();
  if (!settingsPath.empty()) {
    try {
      // Any deferred write still in flight must land before shutdown.
      saveSettings();
    } catch (const std::exception &error) {
      SDL_LogError(LogConfig, "Cannot save settings: %s", error.what());
    }
  }
}

void Engine::applyWindowSettings(const EngineSettings &value, bool geometry) {
  const auto check = [](bool result, const char *operation) {
    if (!result)
      throw std::runtime_error(std::string(operation) + ": " + SDL_GetError());
  };
  if (geometry) {
    int count = 0;
    SDLArrayPtr<SDL_DisplayID> displays(SDL_GetDisplays(&count));
    if (!displays || count <= 0)
      throw std::runtime_error("No displays are available");
    // SDL3 identifies displays by SDL_DisplayID; an index is meaningful only
    // inside this SDL_GetDisplays() snapshot. An out-of-range selection cannot
    // be resolved, so reject it instead of silently persisting a display the
    // user never selected.
    const int displayIndex = value.display;
    if (displayIndex < 0 || displayIndex >= count)
      throw std::runtime_error("Configured display is unavailable");
    const auto display = displays.get()[displayIndex];
    const auto flags = SDL_GetWindowFlags(window.get());
    const bool fullscreen = flags & SDL_WINDOW_FULLSCREEN;
    const bool wantsFullscreen = value.mode != WindowMode::Windowed;
    SDL_DisplayMode exclusive{};
    const SDL_DisplayMode *desiredMode = nullptr;
    if (value.mode == WindowMode::Exclusive) {
      if (value.fullscreenWidth > 0) {
        check(SDL_GetClosestFullscreenDisplayMode(
                  display, value.fullscreenWidth, value.fullscreenHeight,
                  value.refreshRate, true, &exclusive),
              "Find fullscreen mode");
      } else {
        const auto *desktop = SDL_GetDesktopDisplayMode(display);
        if (!desktop)
          throw std::runtime_error(SDL_GetError());
        // The desktop mode is not necessarily an enumerated exclusive mode.
        // Ask SDL for an actual supported mode (normally the same desktop tuple).
        check(SDL_GetClosestFullscreenDisplayMode(
                  display, desktop->w, desktop->h, desktop->refresh_rate,
                  true, &exclusive),
              "Find desktop-sized exclusive fullscreen mode");
      }
      desiredMode = &exclusive;
    }
    const auto *activeMode = SDL_GetWindowFullscreenMode(window.get());
    const bool sameMode =
        (!desiredMode && !activeMode) ||
        (desiredMode && activeMode && desiredMode->w == activeMode->w &&
         desiredMode->h == activeMode->h &&
         std::abs(desiredMode->refresh_rate - activeMode->refresh_rate) <
             0.001f &&
         desiredMode->pixel_density == activeMode->pixel_density);
    const bool modeChanged =
        fullscreen != wantsFullscreen ||
        (wantsFullscreen &&
         (SDL_GetDisplayForWindow(window.get()) != display || !sameMode));
    if (fullscreen && modeChanged) {
      check(SDL_SetWindowFullscreen(window.get(), false), "Leave fullscreen");
      check(SDL_SyncWindow(window.get()), "Wait for windowed mode");
    }
    if (bool(flags & SDL_WINDOW_RESIZABLE) != value.resizable)
      check(SDL_SetWindowResizable(window.get(), value.resizable),
            "Set resizable");
    int width = 0, height = 0;
    check(SDL_GetWindowSize(window.get(), &width, &height), "Get window size");
    if ((!fullscreen || modeChanged) &&
        (width != value.width || height != value.height) &&
        canChangeDisplaySize())
      check(SDL_SetWindowSize(window.get(), value.width, value.height),
            "Set window size");
    if (SDL_GetDisplayForWindow(window.get()) != display)
      check(SDL_SetWindowPosition(window.get(),
                                  SDL_WINDOWPOS_CENTERED_DISPLAY(display),
                                  SDL_WINDOWPOS_CENTERED_DISPLAY(display)),
            "Move window to display");
    if (wantsFullscreen && modeChanged) {
      check(SDL_SetWindowFullscreenMode(window.get(), desiredMode),
            "Set fullscreen mode");
      check(SDL_SetWindowFullscreen(window.get(), true), "Enter fullscreen");
      check(SDL_SyncWindow(window.get()), "Wait for fullscreen mode");
    }
  }
  int vsync = 0;
  check(SDL_GetRenderVSync(renderer.get(), &vsync), "Get VSync");
  if (vsync != (value.vsync ? 1 : 0))
    check(SDL_SetRenderVSync(renderer.get(), value.vsync ? 1 : 0), "Set VSync");
#if defined(__ANDROID__) || defined(ANDROID)
  // Android physical refresh selection is a Window/Surface preference and is
  // not reliably represented by SDL's desktop fullscreen mode API. Re-apply
  // the persisted physical tuple after the SDL window exists.
  if (value.fullscreenWidth > 0 && value.fullscreenHeight > 0 &&
      value.refreshRate > 0.0f) {
    const auto modes = AndroidEnumerateDisplayModes();
    const auto match = std::find_if(modes.begin(), modes.end(), [&](const auto &mode) {
      return mode.width == value.fullscreenWidth &&
             mode.height == value.fullscreenHeight &&
             std::abs(mode.refreshRate - value.refreshRate) < 0.05f;
    });
    if (match != modes.end() && !AndroidRequestDisplayMode(match->modeId))
      throw std::runtime_error("Request Android display mode failed");
  }
#endif
}

void Engine::applySettings(const EngineSettings &value, bool persist) {
  value.validate();
  if (value.display != settings.display) {
    // Reject an explicitly selected missing monitor before any settings are
    // persisted. Keep non-display edits usable after a monitor is unplugged.
    int displayCount = 0;
    SDLArrayPtr<SDL_DisplayID> displays(SDL_GetDisplays(&displayCount));
    if (!displays || value.display < 0 || value.display >= displayCount)
      throw std::invalid_argument("Requested display is unavailable");
  }
  if (value.renderer != settings.renderer)
    throw std::invalid_argument(
        "Changing the renderer requires an engine restart");
#if KOTONOHA_ENABLE_UPSCALER
  if (!upscaler->supports(value.upscaling.backend))
    throw std::invalid_argument(
        "Upscaler is unavailable for the current renderer");
#endif
  std::unique_ptr<UI> nextUI, nextVNUI;
  if (value.fontPath != settings.fontPath)
    nextUI = std::make_unique<UI>(value.fontPath);
  if (value.vnFontPath != settings.vnFontPath ||
      value.fontPath != settings.fontPath)
    nextVNUI = std::make_unique<UI>(
        value.vnFontPath.empty() ? value.fontPath : value.vnFontPath);
  const auto previous = settings;
  const bool geometryChanged =
      value.width != previous.width || value.height != previous.height ||
      value.display != previous.display || value.mode != previous.mode ||
      value.resizable != previous.resizable ||
      value.fullscreenWidth != previous.fullscreenWidth ||
      value.fullscreenHeight != previous.fullscreenHeight ||
      value.refreshRate != previous.refreshRate;
  try {
    if (geometryChanged || value.vsync != previous.vsync)
      applyWindowSettings(value, geometryChanged);
    upscaler->configure(value.upscaling);
    audio.setMasterVolume(value.masterVolume);
    audio.setMasterMuted(value.masterMuted);
    audio.setUserVolumes(value.channelVolumes);
    settings = value;
#if !KOTONOHA_ENABLE_UPSCALER
    settings.upscaling = {};
    settings.upscaling.backend = UpscaleBackend::None;
#endif
    if (persist)
      saveSettings();
  } catch (const std::exception &error) {
    const std::string failure = error.what();
    settings = previous;
    try {
      if (geometryChanged || value.vsync != previous.vsync)
        applyWindowSettings(previous, geometryChanged);
      upscaler->configure(previous.upscaling);
      audio.setMasterVolume(previous.masterVolume);
      audio.setMasterMuted(previous.masterMuted);
      audio.setUserVolumes(previous.channelVolumes);
    } catch (const std::exception &rollback) {
      throw std::runtime_error(
          failure + "; settings rollback failed: " + rollback.what());
    }
    throw;
  }
  if (nextUI) {
    nextUI->setTranslation(&translation);
    nextUI->setPixelDensity(ui->pixelDensity());
    ui = std::move(nextUI);
  }
  if (nextVNUI) {
    nextVNUI->setPixelDensity(vnUI->pixelDensity());
    vnUI = std::move(nextVNUI);
  }
  for (int category : {LogCore, LogConfig, LogMedia, LogUpscaler, LogUI})
#if defined(KOTONOHA_DISTRIBUTION_BUILD)
    SDL_SetLogPriority(category, SDL_LOG_PRIORITY_ERROR);
#else
    SDL_SetLogPriority(category, settings.logPriority);
#endif
  frameClock.reset();
  SDL_LogInfo(LogConfig, "Applied window/render settings");
}

void Engine::saveSettings() const {
  if (!settingsPath.empty()) {
    // Serialize an explicit durable save against older debounced writes.
    settingsSaveQueue().flush();
    settings.save(settingsPath);
  }
}

void Engine::scheduleSettingsSave() const {
  settingsSaveQueue().schedule(settingsPath, settings);
}

void Engine::openSettings() {
  synchronizeTimeline();
  settingsMenu->open();
  timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
}

bool Engine::isStoryPaused(bool includeBrowser) const {
  return agentPaused || (includeBrowser && browserPlaybackBlockedCache_) ||
         runtime.hasPausingScene() ||
         (settingsMenu && settingsMenu->isOpen())
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
         || (debug && debug->pausesStory())
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
         || (dubbing && dubbing->visible())
#endif
      ;
}

void Engine::setAgentPaused(bool value) {
  agentPaused = value;
  timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
  frameClock.reset();
}

void Engine::synchronizeTimeline() {
  double delta = frameClock.seconds();
  frameClock.reset();
#ifdef __EMSCRIPTEN__
  // Asyncify suspends the caller. Don't charge the wait to story time when
  // that frame resumes (including time spent waiting for a network retry).
  const double wait = EM_ASM_DOUBLE({
    return typeof window.KotonohaTakeAssetWaitSeconds == "function"
               ? window.KotonohaTakeAssetWaitSeconds()
               : 0;
  });
  delta = std::max(0.0, delta - wait);
#endif
  storyFrameDeltaSeconds_ = isStoryPaused() ? 0.0 : delta;
  timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
  timeline->update(delta);
  synchronizeNodeClock(delta);
}

std::string Engine::activeNode() {
  if (runtime.GetState() != GameState::Gameplay)
    return {};
  auto custom = runtime.debugNode();
  if (!custom.empty())
    return custom;
  const auto &manager = GetVNManagerRuntime(*this);
  const int id = manager.getCurrentNodeId();
  return id < 0 || manager.isFinished() ? std::string() : std::to_string(id);
}

bool Engine::usesTimedNodeClock() {
  return runtime.debugNode().empty()
             ? GetVNManagerRuntime(*this).getMode() == ScriptMode::Timed
             : runtime.usesTimedNodeClock();
}

double Engine::activeNodeSeconds() {
  const auto node = activeNode();
  if (node.empty())
    return 0;
  if (usesTimedNodeClock() && !runtime.debugNode().empty()) {
    if (auto seconds = runtime.debugNodeSeconds())
      return *seconds;
    throw std::logic_error("Timed native runtime has no node clock");
  }
  if (usesTimedNodeClock()) {
    return timeline->seconds();
  }
  return activeClockNode() == clockNode ? nodeSeconds : 0;
}

double Engine::activeEventSeconds() {
  const auto node = activeNode();
  if (node.empty())
    return 0;
  if (usesTimedNodeClock()) {
    if (runtime.debugNode().empty())
      return timeline->seconds();
    if (runtime.nodeClockKey().empty()) {
      if (auto seconds = runtime.debugNodeSeconds())
        return *seconds;
      throw std::logic_error("Timed native runtime has no node clock");
    }
  }
  return node == clockEvent ? eventSeconds : 0;
}

std::string Engine::activeClockNode() {
  const auto node = activeNode();
  if (node.empty())
    return {};
  const auto key = runtime.nodeClockKey();
  return key.empty() ? node : key;
}

void Engine::resetNodeClock() {
  clockNode = activeClockNode();
  nodeSeconds = 0;
  clockEvent = activeNode();
  eventSeconds = 0;
}

void Engine::synchronizeNodeClock(double delta) {
  const auto event = activeNode();
  if (event != clockEvent) {
    clockEvent = event;
    eventSeconds = 0;
  } else if (!event.empty() && !isStoryPaused()) {
    eventSeconds += delta;
  }

  const auto node = activeClockNode();
  if (node != clockNode) {
    clockNode = node;
    nodeSeconds = 0;
  } else if (!node.empty() && !isStoryPaused()) {
    nodeSeconds += delta;
  }
}

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
void Engine::advanceTimeline(double seconds) {
  if (!std::isfinite(seconds) || seconds < 0 || seconds > 60)
    throw std::invalid_argument(
        "Timeline step must be between 0 and 60 seconds");
  if (!agentPaused || runtime.hasPausingScene() || debug->pausesStory() ||
      settingsMenu->isOpen())
    throw std::logic_error("Pause via MCP and close game/debug modals before "
                           "stepping an active timeline");
  if (runtime.advanceStoryTime(seconds)) {
    const auto event = activeNode();
    if (!event.empty() && event == clockEvent)
      eventSeconds += seconds;
    else {
      clockEvent = event;
      eventSeconds = 0;
    }
    const auto node = activeClockNode();
    if (!node.empty() && node == clockNode)
      nodeSeconds += seconds;
    else {
      clockNode = node;
      nodeSeconds = 0;
    }
    frameClock.reset();
    return;
  }
  if (!timeline->isPlaying())
    throw std::logic_error("No active timeline to step");
  timeline->setPaused(false);
  agentPaused = false;
  try {
    timeline->update(seconds);
    runtime.update();
    agentPaused = true;
    timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
  } catch (...) {
    agentPaused = true;
    timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
    throw;
  }
  frameClock.reset();
}
#endif

void Engine::setTranslation(const std::string &section,
                            const std::string &original,
                            const std::string &translated) {
  auto &dictionary = translation.mutableSections()[section];
  auto found = dictionary.find(original);
  auto previous = found == dictionary.end() ? original : found->second;
  if (previous == translated)
    return;
  dictionary[original] = translated;
  const int route = runtime.translationRoute();
  if (route >= 0 && section != "nodo" && section != std::to_string(route))
    return;
  for (auto *scene : runtime.GetActiveScenes())
    if (scene)
      scene->translationChanged(original, previous,
                                translated.empty() ? original : translated);
}

void Engine::SetAssetProvider(std::shared_ptr<AssetProvider> provider) {
  if (!provider)
    throw std::invalid_argument("Asset provider is required");
  if (!settings.assetOverlayPath.empty())
    provider->setOverlay(settings.assetOverlayPath);
  assets = std::move(provider);
#if !defined(__EMSCRIPTEN__)
  installNativePrefetchFor(runtime, assets);
#endif
  SDL_LogInfo(LogCore, "Asset provider: %s", assets->name().c_str());
}

std::filesystem::path Engine::ensureAssetOverlay() {
  auto root = assets->overlayDirectory();
  // A game may mount bundled artwork as a read-only input overlay. Dubbing
  // must not write into that bundle when no user overlay was selected.
  if (!root.empty() && !settings.assetOverlayPath.empty())
    return root;
  root = runtime.debugAssetOverlayDirectory();
  if (root.empty())
    root = documentsDirectory(runtime.identify) / "overlay";
  std::filesystem::create_directories(root);
  assets->setOverlay(root);
  settings.assetOverlayPath = root.string();
  settingsSaveQueue().schedule(settingsPath, settings);
  SDL_LogInfo(LogCore, "Created engine asset overlay: %s",
              root.string().c_str());
  return assets->overlayDirectory();
}

SDL_FPoint Engine::screenSize() const {
  int width = 0, height = 0;
  if (!SDL_GetWindowSize(window.get(), &width, &height))
    throw std::runtime_error(SDL_GetError());
  return {static_cast<float>(width), static_cast<float>(height)};
}

void Engine::configureRenderSpace(RenderSpace space) {
  int pixelWidth = 0, pixelHeight = 0;
  if (!SDL_GetRenderOutputSize(renderer.get(), &pixelWidth, &pixelHeight))
    throw std::runtime_error(SDL_GetError());
  if (pixelWidth <= 0 || pixelHeight <= 0)
    return;
  const auto screen = screenSize();
  const bool novel = space == RenderSpace::Novel;
  const SDL_Point view = runtime.viewport();
  const int width = novel ? view.x : std::max(1, static_cast<int>(screen.x));
  const int height = novel ? view.y : std::max(1, static_cast<int>(screen.y));
  if (!SDL_SetRenderViewport(renderer.get(), nullptr) ||
      !SDL_SetRenderClipRect(renderer.get(), nullptr) ||
      !SDL_SetRenderScale(renderer.get(), 1, 1))
    throw std::runtime_error(SDL_GetError());
  if (!SDL_SetRenderLogicalPresentation(renderer.get(), width, height,
                                        novel
                                            ? runtime.novelLogicalPresentation()
                                            : SDL_LOGICAL_PRESENTATION_STRETCH))
    throw std::runtime_error(SDL_GetError());
  SDL_FRect presentation;
  if (!SDL_GetRenderLogicalPresentationRect(renderer.get(), &presentation))
    throw std::runtime_error(SDL_GetError());
  ui->setPixelDensity(presentation.w / width);
  vnUI->setPixelDensity(presentation.w / width);
}

void Engine::refreshBrowserPlaybackState() {
  const bool blocked = browserMediaPlaybackBlocked();
  if (blocked && !browserPlaybackBlockedCache_) {
    // A native browser pause can swallow the release of a previously held
    // action. Reset device/gesture state just as on focus loss, before
    // rejecting subsequent gameplay input. No synthetic click is dispatched.
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    lost.window.windowID = SDL_GetWindowID(window.get());
    browserPlaybackBlockedCache_ = true;
    inputActions.reset();
    navRepeater.reset();
    (void)controllerNavigation.process(lost);
    SDL_Event ignored{};
    (void)touchPointer.translate(lost, *window, ignored);
    screenCapturedMouseButtons = 0;
    // Both the game and engine settings must release any held state.
    if (runtime.engineSplashActive())
      runtime.handleEngineSplashEvent(lost);
    else
      runtime.onEvent(lost);
    if (settingsMenu->isOpen())
      settingsMenu->onEvent(lost);
  }
  if (blocked != browserPlaybackBlockedCache_ || blocked)
    frameClock.reset();
  browserPlaybackBlockedCache_ = blocked;
}

#ifdef __EMSCRIPTEN__
int Engine::browserWebGLGeneration() const {
  return EM_ASM_INT({
    const context = Module["kotonohaWebGLContext"];
    return context ? (context.lost ? -1 : context.generation) : 0;
  });
}

void Engine::recreateWebGLRenderer() {
  int width = 0, height = 0;
  if (!SDL_GetWindowSize(window.get(), &width, &height))
    throw std::runtime_error(SDL_GetError());
  const auto flags = SDL_GetWindowFlags(window.get()) &
                     (SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                      SDL_WINDOW_OPENGL);
  const bool textInput = SDL_TextInputActive(window.get());
  SDL_Rect inputArea{};
  int inputCursor = 0;
  const bool hasInputArea =
      textInput && SDL_GetTextInputArea(window.get(), &inputArea, &inputCursor);

  // Destroy SDL dependents before their renderer. Scene/VM/decoder state and
  // the HTTP byte cache outlive the renderer and will populate the new GPU.
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  debug.reset();
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
  dubbing.reset();
#endif
  runtime.releaseEngineSplashRendererResources();
  for (const auto &entry : sharedScenes)
    entry.second->releaseRendererResources();
  timeline->releaseRendererResources();
  forcedSubtitles->releaseRendererResources();
  ui->releaseRendererResources();
  vnUI->releaseRendererResources();
  visualTransition.reset();
  novelTarget.reset();
  novelTargetWidth = novelTargetHeight = 0;
  assets->clearCache();
  upscaler.reset();
  renderer.reset();
  // Emscripten unregisters input handlers on the canvas when the old GL
  // context is destroyed. A new SDL window binds them to the same DOM canvas.
  window.reset();
  window.reset(
      SDL_CreateWindow(activeWindowTitle.c_str(), width, height, flags));
  if (!window)
    throw std::runtime_error(std::string("Cannot restore WebGL window: ") +
                             SDL_GetError());
  SDL_ShowWindow(window.get());
  renderer.reset(SDL_CreateRenderer(window.get(), "opengles2"));
  if (!renderer)
    throw std::runtime_error(std::string("Cannot restore WebGL renderer: ") +
                             SDL_GetError());
  upscaler = std::make_unique<Upscaling>(*renderer);
  upscaler->configure(settings.upscaling);
  applyWindowSettings(settings, false);
  configureRenderSpace(RenderSpace::Novel);
  if (hasInputArea)
    SDL_SetTextInputArea(window.get(), &inputArea, inputCursor);
  if (textInput)
    SDL_StartTextInput(window.get());
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  debug = std::make_unique<DebugOverlay>(*this);
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
  dubbing = std::make_unique<DubbingOverlay>(*this);
#endif
  inputActions.reset();
  navRepeater.reset();
  touchPointer = {};
  controllerNavigation = {};
  screenCapturedMouseButtons = 0;
  frameClock.reset();
  SDL_LogInfo(LogCore, "WebGL renderer restored");
}
#endif

SDL_AppResult Engine::Event(EventPtr event) {
  if (!event)
    return SDL_APP_CONTINUE;
#ifdef __EMSCRIPTEN__
  if (webGLGeneration && browserWebGLGeneration() != *webGLGeneration)
    return event->type == SDL_EVENT_QUIT ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
#endif
  // A physical contact already enters as a finger event. Our own translated
  // pointers enter dispatchEvent directly; only discard SDL's duplicate here.
  if (((event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        event->type == SDL_EVENT_MOUSE_BUTTON_UP) &&
       event->button.which == SDL_TOUCH_MOUSEID) ||
      (event->type == SDL_EVENT_MOUSE_MOTION &&
       event->motion.which == SDL_TOUCH_MOUSEID) ||
      (event->type >= SDL_EVENT_FINGER_DOWN &&
       event->type <= SDL_EVENT_FINGER_CANCELED &&
       event->tfinger.touchID == SDL_MOUSE_TOUCHID))
    return SDL_APP_CONTINUE;
  // Keep the A/B preference at the outer edge so every component and runtime
  // sees the same physical layout. Recursive navigation events only carry the
  // D-pad, which the swap deliberately leaves untouched.
  const SDL_Event normalized =
      NormalizeControllerEvent(*event, settings.swapControllerAB);
  event = &normalized;
  session.deviceEvent(*event);
  refreshBrowserPlaybackState();
  if (browserPlaybackBlockedCache_ && interactiveInput(*event))
    return SDL_APP_CONTINUE;
  // Startup owns input until the port is initialized. Do not invoke any
  // port-specific event handlers or synthesize a second activation.
  if (runtime.engineSplashActive()) {
    if (event->type == SDL_EVENT_QUIT)
      return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
      inputActions.reset();
      navRepeater.reset();
      (void)controllerNavigation.process(*event);
    }
    int w = 0, h = 0, outW = 0, outH = 0;
    if (SDL_GetWindowSize(window.get(), &w, &h) && w > 0 && h > 0 &&
        SDL_GetRenderOutputSize(renderer.get(), &outW, &outH)) {
      SDL_Event logical{};
      const auto view = runtime.viewport();
      convertEventCoordinates(event, outW, outH, w, h, view.x, view.y, true,
                              logical);
      runtime.handleEngineSplashEvent(logical);
    }
    return SDL_APP_CONTINUE;
  }
  // Advance the story clock before activation, so an expired timed choice
  // cannot accept a late answer between rendered frames. Motion events must
  // not repeatedly seek/decode media.
  if (timeline->isPlaying() &&
      (event->type == SDL_EVENT_KEY_DOWN ||
       event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
       event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION ||
       event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
       event->type == SDL_EVENT_MOUSE_BUTTON_UP ||
       event->type == SDL_EVENT_FINGER_DOWN ||
       event->type == SDL_EVENT_FINGER_UP))
    synchronizeTimeline();
  if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST)
    screenCapturedMouseButtons = 0;
#if defined(__ANDROID__) || defined(ANDROID)
  if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
    for (auto &action : mobileTouch.translate(*event, *window,
                                              settingsMenu->isOpen())) {
      const auto result = dispatchEvent(&action);
      if (result != SDL_APP_CONTINUE)
        return result;
    }
  }
  if (event->type >= SDL_EVENT_FINGER_DOWN &&
      event->type <= SDL_EVENT_FINGER_CANCELED) {
    for (auto &action : mobileTouch.translate(*event, *window,
                                              settingsMenu->isOpen())) {
      const auto result = dispatchEvent(&action);
      if (result != SDL_APP_CONTINUE) return result;
    }
    return SDL_APP_CONTINUE;
  }
#endif
  const Uint64 nowMs = SDL_GetTicks();
  const auto navigation = controllerNavigation.process(*event);
  // Synthetic D-pad releases must also reach the runtime when a controller
  // disconnects or the window loses focus, not only on axis motion.
  for (auto button : navigation) {
    const auto result = Event(&button);
    if (result != SDL_APP_CONTINUE)
      return result;
  }
  if (event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION &&
      (event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ||
       event->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY))
    return SDL_APP_CONTINUE;
  navRepeater.process(*event, nowMs);
  inputActions.process(*event, nowMs);
  SDL_Event pointer{};
  const bool nativeTouch = runtime.continuousTouch() || settingsMenu->isOpen();
  const bool pointerEvent =
      touchPointer.translate(*event, *window, pointer, nativeTouch);
  const bool touchGesture =
      event->type >= SDL_EVENT_FINGER_DOWN &&
      event->type <= SDL_EVENT_FINGER_CANCELED &&
      (inputActions.back(*event) || inputActions.backlog(*event));
  bool translate = pointerEvent;
  if (touchGesture)
    translate = touchPointer.cancel(*window, pointer) || translate;
  const auto result = dispatchEvent(event, !translate);
  if (result == SDL_APP_CONTINUE && !nativeTouch &&
      event->type >= SDL_EVENT_FINGER_DOWN &&
      event->type <= SDL_EVENT_FINGER_CANCELED && inputActions.skip(*event)) {
    SDL_Event skipKey{};
    skipKey.type = SDL_EVENT_KEY_DOWN;
    skipKey.key.key = SDLK_S;
    skipKey.key.down = true;
    dispatchEvent(&skipKey);
  }
  if (translate && result == SDL_APP_CONTINUE)
    return dispatchEvent(&pointer);
  return result;
}
SDL_AppResult Engine::dispatchEvent(EventPtr event, bool allowTouchTap) {
  if (!event)
    return SDL_APP_CONTINUE;
  if (event->type == SDL_EVENT_QUIT)
    return SDL_APP_SUCCESS;
  // The outer Event/Iterate entry samples browser media state once; synthetic
  // pointer edges and repeat events reuse it instead of crossing JS per edge.
  if (browserPlaybackBlockedCache_ && interactiveInput(*event))
    return SDL_APP_CONTINUE;
  const bool synthesizeTouch =
      !runtime.continuousTouch() && !settingsMenu->isOpen();
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  runtime.devInputProcessed(*event);
#endif
  // Iterate() already synchronizes the timeline once per frame. Doing it here
  // as well made every mouse-motion event seek/decode media synchronously.
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  const bool debugConsumed = debug->handleEvent(*event);
  if (debugConsumed) {
    timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
    return SDL_APP_CONTINUE;
  }
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
  if (dubbing->handleEvent(*event)) {
    timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
    return SDL_APP_CONTINUE;
  }
#endif
  int outputW = 0, outputH = 0;
  if (!SDL_GetRenderOutputSize(renderer.get(), &outputW, &outputH))
    throw std::runtime_error(SDL_GetError());
  const auto screenSizePoint = screenSize();
  const int screenW = std::max(1, static_cast<int>(screenSizePoint.x));
  const int screenH = std::max(1, static_cast<int>(screenSizePoint.y));
  SDL_Event screenEvent{};
  convertEventCoordinates(event, outputW, outputH, screenW, screenH, screenW,
                          screenH, false, screenEvent);
  bool consumed =
      !settingsMenu->isOpen() && runtime.onScreenEvent(screenEvent);
  if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
      event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
    const Uint32 buttonMask = SDL_BUTTON_MASK(event->button.button);
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      if (consumed) screenCapturedMouseButtons |= buttonMask;
    } else {
      consumed = consumed || (screenCapturedMouseButtons & buttonMask) != 0;
      screenCapturedMouseButtons &= ~buttonMask;
    }
  }
  const bool touchTap = inputActions.tap();
  if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat &&
      (event->key.key == SDLK_F11 ||
       (event->key.key == SDLK_RETURN && (event->key.mod & SDL_KMOD_ALT)))) {
    auto value = settings;
    value.mode = value.mode == WindowMode::Windowed
                     ? (runtime.preferExclusiveFullscreen() ? WindowMode::Exclusive
                                                           : WindowMode::Borderless)
                     : WindowMode::Windowed;
    try {
      applySettings(value);
    } catch (const std::exception &error) {
      SDL_LogError(LogConfig, "Fullscreen toggle: %s", error.what());
    }
    return SDL_APP_CONTINUE;
  }
  if (event->type == SDL_EVENT_WINDOW_RESIZED &&
      settings.mode == WindowMode::Windowed && event->window.data1 >= 320 &&
      event->window.data2 >= 240) {
    settings.width = event->window.data1;
    settings.height = event->window.data2;
  }
  const SDL_Point view = runtime.viewport();
  SDL_Event logical{};
  convertEventCoordinates(event, outputW, outputH, screenW, screenH, view.x,
                          view.y, true, logical);
  // A game can letterbox/compress only its authored Novel frame without
  // changing the native Screen controls or the engine-wide SettingsMenu.
  // Invert that transform for story/title input so hotspots still align with
  // their pixels after the texture is composed into a shorter rectangle.
  if (!consumed && !settingsMenu->isOpen()) {
    const float novelHeightScale = runtime.narrativePresentationHeightScale();
    if (novelHeightScale > 0.0f && novelHeightScale < 1.0f) {
      const float yInset = view.y * (1.0f - novelHeightScale) * 0.5f;
      if (logical.type == SDL_EVENT_MOUSE_MOTION)
        logical.motion.y = (logical.motion.y - yInset) / novelHeightScale;
      else if (logical.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
               logical.type == SDL_EVENT_MOUSE_BUTTON_UP)
        logical.button.y = (logical.button.y - yInset) / novelHeightScale;
      else if (logical.type >= SDL_EVENT_FINGER_DOWN &&
               logical.type <= SDL_EVENT_FINGER_CANCELED) {
        logical.tfinger.y =
            (logical.tfinger.y - yInset / view.y) / novelHeightScale;
        logical.tfinger.dy /= novelHeightScale;
      }
    }
  }
  const auto frame = UI::designFrame(view);
  SDL_Event framed = UI::toFrame(logical, frame);

  // Manual mobile menu button click detection
  const SDL_FRect mobileMenuButton{16, 16, 76, 36};
  if (isMobilePlatform() && !runtime.ownsMobileMenuButton() &&
      runtime.GetState() == GameState::Gameplay &&
      !settingsMenu->isOpen() && !GetInGameMenuRuntime(*this).IsOpen()) {
    if (!consumed && UI::clicked(framed, mobileMenuButton)) {
      GetInGameMenuRuntime(*this).open();
      if (logical.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        screenCapturedMouseButtons |= SDL_BUTTON_LMASK;
      return SDL_APP_CONTINUE;
    }
  }

  if (!consumed && !settingsMenu->isOpen() && HandleNavigation(*this, logical))
    return SDL_APP_CONTINUE;
  const bool outsideNovel =
      logical.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
      (logical.button.x < 0 || logical.button.x >= view.x ||
       logical.button.y < 0 || logical.button.y >= view.y);
  if (settingsMenu->isOpen()) {
    // The click that launches Settings from a game's native panel owns its
    // release as well. Do not reinterpret that release as a tap on an engine
    // tab underneath the same screen coordinate (e.g. SOMCON -> VN text).
    if (!consumed)
      settingsMenu->onEvent(UI::toFrame(logical, UI::designFrame(view)));
  }
  else if (!consumed && !outsideNovel)
    runtime.onEvent(logical);
  const bool wasPaused = timeline->isPaused();
  timeline->setPaused(isStoryPaused(false), browserPlaybackBlockedCache_);
  if (wasPaused != timeline->isPaused())
    frameClock.reset();
  if (allowTouchTap && touchTap && !consumed && synthesizeTouch &&
      event->type == SDL_EVENT_FINGER_UP) {
    int w = 0, h = 0;
    if (!SDL_GetWindowSize(window.get(), &w, &h) || w <= 0 || h <= 0)
      return SDL_APP_CONTINUE;
    // Hover-first native hitboxes and mouse-only components see the same
    // location even when a device has no physical mouse.
    SDL_Event hover{};
    hover.type = SDL_EVENT_MOUSE_MOTION;
    hover.motion.windowID = SDL_GetWindowID(window.get());
    hover.motion.which = SDL_TOUCH_MOUSEID;
    hover.motion.x = event->tfinger.x * w;
    hover.motion.y = event->tfinger.y * h;
    const auto hovered = dispatchEvent(&hover);
    if (hovered != SDL_APP_CONTINUE)
      return hovered;
    SDL_Event tap{};
    tap.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    tap.button.windowID = SDL_GetWindowID(window.get());
    tap.button.which = SDL_TOUCH_MOUSEID;
    tap.button.button = SDL_BUTTON_LEFT;
    tap.button.down = true;
    tap.button.timestamp = event->tfinger.timestamp;
    tap.button.clicks = 1;
    tap.button.x = event->tfinger.x * w;
    tap.button.y = event->tfinger.y * h;
    const auto pressed = dispatchEvent(&tap);
    if (pressed != SDL_APP_CONTINUE)
      return pressed;
    tap.type = SDL_EVENT_MOUSE_BUTTON_UP;
    tap.button.down = false;
    return dispatchEvent(&tap);
  }
  return SDL_APP_CONTINUE;
}

void Engine::setGameTitle(std::string title) {
  explicitGameTitle = sanitizeDisplayTitle(title);
  refreshGameTitle();
}

void Engine::setWindowSubtitle(std::string subtitle) {
  windowSubtitle = sanitizeDisplayTitle(subtitle);
  refreshGameTitle();
}

void Engine::refreshGameTitle(bool forceWindowUpdate) {
  const std::string latestRuntimeTitle =
      sanitizeDisplayTitle(runtime.gameTitle());
  if (latestRuntimeTitle != runtimeGameTitle)
    runtimeGameTitle = latestRuntimeTitle;

  const std::string nextGameTitle = resolveGameTitle(
      runtime, explicitGameTitle, runtimeGameTitle, optionGameTitle);
  const std::string nextWindowTitle =
      composeWindowTitle(nextGameTitle, windowSubtitle);

  const bool gameChanged = nextGameTitle != activeGameTitle;
  const bool windowChanged = nextWindowTitle != activeWindowTitle;
  if (!forceWindowUpdate && !gameChanged && !windowChanged)
    return;

  activeGameTitle = nextGameTitle;
  activeWindowTitle = nextWindowTitle;
  if (gameChanged && !activeGameTitle.empty()) {
    SDL_SetAppMetadata(activeGameTitle.c_str(), runtime.version.c_str(),
                       runtime.identify.c_str());
    // Generic multi-game runtimes discover the real title after the window was
    // created. Re-resolve the icon so the taskbar matches that title too.
    applyWindowIcon();
  }
  if (window && (forceWindowUpdate || windowChanged)) {
    SDL_SetWindowTitle(window.get(), activeWindowTitle.c_str());
  }
}

SDL_AppResult Engine::Iterate() {
  const char *stage = "frame setup";
  try {
#ifdef __EMSCRIPTEN__
    if (webGLGeneration) {
      const int generation = browserWebGLGeneration();
      if (generation < 0) {
        timeline->setPaused(true);
        frameClock.reset();
        return SDL_APP_CONTINUE;
      }
      if (generation != *webGLGeneration) {
        stage = "WebGL renderer restore";
        recreateWebGLRenderer();
        webGLGeneration = generation;
      }
    }
#endif
    // Share the frame's sample with the timeline and runtime pause checks.
    refreshBrowserPlaybackState();
    settingsSaveQueue().pump();
    const auto notifyFirstFrame = [] {
#ifdef __EMSCRIPTEN__
    // First frame is reachable: only now start background cache warming, so
    // large downloads never compete with WASM startup or the first render.
    static bool firstFrameNotified = false;
    if (!firstFrameNotified) {
      firstFrameNotified = true;
      EM_ASM({
        if (window.KotonohaAssetCache &&
            typeof window.KotonohaAssetCache.onFirstFrame == "function")
          window.KotonohaAssetCache.onFirstFrame();
      });
    }
#endif
    };
    if (runtime.engineSplashActive()) {
#if !defined(KOTONOHA_DISTRIBUTION_BUILD) && KOTONOHA_ENABLE_MCP
      if (mcp && !mcp->pump())
        return SDL_APP_SUCCESS;
#endif
      if (runtime.engineSplashActive() && !browserPlaybackBlockedCache_)
        runtime.pumpEngineSplash();
      if (runtime.engineSplashActive()) {
        configureRenderSpace(RenderSpace::Novel);
        SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 255);
        SDL_RenderClear(renderer.get());
        runtime.renderEngineSplash(*renderer, ui->pixelDensity());
        SDL_RenderPresent(renderer.get());
        assets->completeTextureFrame();
        notifyFirstFrame();
        frameClock.reset();
        return SDL_APP_CONTINUE;
      }
      frameClock.reset();
      inputActions.reset();
      navRepeater.reset();
    }
    refreshGameTitle();
#if KOTONOHA_HAS_DISCORD_RPC
    try {
      auto descriptor = runtime.presenceDescriptor();
      if (descriptor.applicationId.empty())
        descriptor.applicationId = Integrations::kDefaultDiscordApplicationId;
      const std::string sanitizedTitle =
          Integrations::sanitizePresenceText(activeGameTitle);
      if (!sanitizedTitle.empty() &&
          (descriptor.name.empty() ||
           descriptor.applicationId ==
               Integrations::kDefaultDiscordApplicationId))
        descriptor.name = sanitizedTitle;
      const auto presenceState = [&] {
        switch (runtime.GetState()) {
        case GameState::Splash:
          return Integrations::RichPresence::State::Loading;
        case GameState::Menu:
          return Integrations::RichPresence::State::Menu;
        case GameState::Gameplay:
          return Integrations::RichPresence::State::Gameplay;
        }
        return Integrations::RichPresence::State::Gameplay;
      }();
      presence.update(descriptor, runtime.presenceDetails(), presenceState,
                      settingsPath);
    } catch (...) {
      // Rich presence is optional and must never stop the game.
    }
#endif
    if (translationDumpComplete)
      return SDL_APP_SUCCESS;
    const Uint64 nowMs = SDL_GetTicks();
    for (auto repeated : navRepeater.update(nowMs)) {
      const auto repeatResult = dispatchEvent(&repeated);
      if (repeatResult != SDL_APP_CONTINUE)
        return repeatResult;
    }
    if (inputActions.pollLongPress(nowMs)) {
      SDL_Event cancelPtr{};
      if (touchPointer.cancel(*window, cancelPtr))
        dispatchEvent(&cancelPtr);
      SDL_Event menuKey{};
      menuKey.type = SDL_EVENT_KEY_DOWN;
      menuKey.key.key = SDLK_ESCAPE;
      menuKey.key.down = true;
      const auto longPressResult = dispatchEvent(&menuKey);
      if (longPressResult != SDL_APP_CONTINUE)
        return longPressResult;
    }
    configureRenderSpace(RenderSpace::Novel);
    synchronizeTimeline();
#if !defined(KOTONOHA_DISTRIBUTION_BUILD) && KOTONOHA_ENABLE_MCP
    if (mcp && !mcp->pump())
      return SDL_APP_SUCCESS;
#endif
    // A browser media-control pause must also stop game logic, not just the
    // timeline clock. Continue rendering so native browser controls remain
    // usable; resume automatically as soon as browser playback resumes.
    if (browserPlaybackBlockedCache_) {
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
      stage = "runtime idle";
      runtime.devIdle();
#endif
    } else {
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
      if (!runtime.devPauseRequested() || runtime.devConsumeStep()) {
        stage = "runtime update";
        runtime.update();
      } else {
        stage = "runtime idle";
        runtime.devIdle();
      }
#else
      stage = "runtime update";
      runtime.update();
#endif
    }
    // Ports with custom update() loops may never call Runtime::update().
    // Sampling here keeps the predictive browser cache fed for every game.
    runtime.publishCurrentPredictiveNode();
    stage = "frame preparation";
    synchronizeNodeClock(0);
    forcedSubtitles->updateForActiveNode();
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
    debug->update();
#endif

    // Clear the native output first so the letterbox outside the fitted Novel
    // presentation remains deterministic even when the Novel itself is rendered
    // into a reduced intermediate target.
    SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 0);
    SDL_RenderClear(renderer.get());

    const SDL_Point novelView = runtime.viewport();
    // Prevent low-resolution intermediate targets from enlarging TTF glyphs.
    const float novelScale =
        runtime.requiresNativeTextResolution() ? 1.0f : settings.renderScale;
    const bool scaledNovel = novelScale < 0.9999f;
    const bool ownedNovel = scaledNovel || runtime.useOwnedNarrativeTarget();
    if (ownedNovel) {
      SDL_FRect presentation{};
      if (!SDL_GetRenderLogicalPresentationRect(renderer.get(), &presentation))
        throw std::runtime_error(SDL_GetError());
      const int targetWidth = std::max(
          1, static_cast<int>(std::lround(presentation.w * novelScale)));
      const int targetHeight = std::max(
          1, static_cast<int>(std::lround(presentation.h * novelScale)));
      if (!novelTarget || novelTargetWidth != targetWidth ||
          novelTargetHeight != targetHeight) {
        TexturePtr next(SDL_CreateTexture(
            renderer.get(), SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
            targetWidth, targetHeight));
        if (!next ||
            !SDL_SetTextureScaleMode(next.get(), SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(next.get(), SDL_BLENDMODE_NONE))
          throw std::runtime_error(SDL_GetError());
        novelTarget = std::move(next);
        novelTargetWidth = targetWidth;
        novelTargetHeight = targetHeight;
      }
      if (!SDL_SetRenderTarget(renderer.get(), novelTarget.get()) ||
          !SDL_SetRenderViewport(renderer.get(), nullptr) ||
          !SDL_SetRenderClipRect(renderer.get(), nullptr) ||
          !SDL_SetRenderScale(renderer.get(), 1, 1) ||
          !SDL_SetRenderLogicalPresentation(renderer.get(), novelView.x,
                                            novelView.y,
                                            SDL_LOGICAL_PRESENTATION_STRETCH))
        throw std::runtime_error(SDL_GetError());
      ui->setPixelDensity(
          std::min(static_cast<float>(targetWidth) / novelView.x,
                   static_cast<float>(targetHeight) / novelView.y));
      SDL_SetRenderDrawColor(renderer.get(), 0, 0, 0, 0);
      if (!SDL_RenderClear(renderer.get()))
        throw std::runtime_error(SDL_GetError());
    }

    stage = "background render";
    runtime.renderBackground(*renderer, ui->pixelDensity());
    const auto design = UI::designFrame(runtime.viewport());
    {
      UI::FrameScope scope(*renderer, design);
      timeline->renderVideo(*renderer);
      timeline->renderSubtitles(*renderer);
    }
    stage = "scene render";
    runtime.render(*renderer, ui->pixelDensity());
    runtime.renderScene(*forcedSubtitles, *renderer, ui->pixelDensity());
    stage = "overlay render";
    runtime.renderOverlay(*renderer, ui->pixelDensity());
    if (ownedNovel) {
      if (runtime.useOwnedNarrativeTarget() &&
          !visualTransition.compose(
              *renderer, *novelTarget, runtime.narrativeFrameDrawable(),
              runtime.narrativeBoundaryFrame(), runtime.narrativeVisualOwner()))
        throw std::runtime_error(SDL_GetError());
      // VisualTransition::compose/copy temporarily disables logical
      // presentation for 1:1 texture snapshots. Restore the Novel logical
      // presentation before renderNarrativeOverlay so narrative overlays fill
      // the complete Novel viewport at every resolution and renderScale.
      if (!SDL_SetRenderTarget(renderer.get(), novelTarget.get()) ||
          !SDL_SetRenderViewport(renderer.get(), nullptr) ||
          !SDL_SetRenderClipRect(renderer.get(), nullptr) ||
          !SDL_SetRenderScale(renderer.get(), 1, 1) ||
          !SDL_SetRenderLogicalPresentation(renderer.get(), novelView.x,
                                            novelView.y,
                                            SDL_LOGICAL_PRESENTATION_STRETCH))
        throw std::runtime_error(SDL_GetError());
      runtime.renderNarrativeOverlay(*renderer, ui->pixelDensity());
      if (!SDL_SetRenderTarget(renderer.get(), nullptr))
        throw std::runtime_error(SDL_GetError());
      configureRenderSpace(RenderSpace::Novel);
      // The media/image upscalers have already run at their existing call
      // sites. This copy only maps the reduced Novel raster back to the fitted
      // physical presentation, avoiding a second upscaler pass over the whole
      // frame.
      const float heightScale = runtime.narrativePresentationHeightScale();
      if (!std::isfinite(heightScale) || heightScale <= 0.0f ||
          heightScale > 1.0f)
        throw std::invalid_argument("Invalid Novel presentation height scale");
      const SDL_FRect presentedNovel{
          0.0f, novelView.y * (1.0f - heightScale) * 0.5f,
          static_cast<float>(novelView.x), novelView.y * heightScale};
      if (!SDL_RenderTexture(renderer.get(), novelTarget.get(), nullptr,
                             &presentedNovel))
        throw std::runtime_error(SDL_GetError());
    }
    configureRenderSpace(RenderSpace::Screen);
    stage = "screen render";
    runtime.renderScreen(*renderer, ui->pixelDensity());
    if (settingsMenu->isOpen()) {
      configureRenderSpace(RenderSpace::Novel);
      {
        UI::FrameScope scope(*renderer, design);
        settingsMenu->render(*renderer);
      }
      configureRenderSpace(RenderSpace::Screen);
    }
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
    debug->renderMenu(*renderer);
    runtime.devControlPump(*renderer);
#endif
#if defined(KOTONOHA_PLAYER_DUBBING)
    dubbing->render(*renderer);
#endif
    SDL_RenderPresent(renderer.get());
    assets->completeTextureFrame();
    notifyFirstFrame();
    configureRenderSpace(RenderSpace::Novel);
    return SDL_APP_CONTINUE;
  } catch (const std::bad_alloc &) {
    throw std::runtime_error(std::string("Memory allocation failed during ") +
                             stage);
  }
}

void Engine::dumpTranslation(const std::string &path) {
  auto sources = runtime.translationSources();
  for (auto &[route, texts] : GetVNManagerRuntime(*this).translationSources()) {
    auto &target = sources[route];
    target.insert(target.end(), texts.begin(), texts.end());
  }
  if (sources.empty())
    throw std::logic_error(
        "No texts to export: load a script or start a game with text routes");
  translation.dump(path, sources);
}

} // namespace Kotonoha
