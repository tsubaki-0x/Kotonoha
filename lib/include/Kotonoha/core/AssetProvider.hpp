#pragma once

#include <Kotonoha/core/AssetOverlay.hpp>
#include <Kotonoha/core/SDL.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Kotonoha {
namespace Filesystem { class Filesystem; }
class Upscaling;
enum class AssetSource { Effective, Original };

// Decoded PCM in the layout described by `spec`.
struct AudioClip {
  SDL_AudioSpec spec{};
  std::vector<Uint8> data;
};

// Optional random-access byte source for assets that can be streamed without
// first materializing their complete contents. Implementations keep their own
// cursor and must support absolute seeks within [0, size()].
class AssetStream {
public:
  virtual ~AssetStream() = default;
  virtual std::uint64_t size() const = 0;
  virtual std::uint64_t tell() const = 0;
  virtual std::size_t read(Uint8 *buffer, std::size_t size) = 0;
  virtual bool seek(std::uint64_t position) = 0;
};

// Source of every game asset the engine loads (pictures, sounds, media and
// data). Games replace the default file system provider to read archives,
// disc images or custom formats; overriding a decoder changes how an asset
// becomes an SDL object without changing its consumers.
class AssetProvider {
  struct TextureEntry {
    std::shared_ptr<TexturePtr> texture;
    std::uint64_t bytes;
    std::uint64_t lastFrame;
    bool legacyBorrow = false;
  };
  std::unordered_map<std::string, TextureEntry> textures;
  SDL_Renderer *textureRenderer = nullptr;
  std::uint64_t textureBytes_ = 0;
  std::uint64_t textureBudget_ = 0;
  std::uint64_t textureFrame_ = 1;
  bool prewarmTextureUpscaling_ = true;

  void clearTextures();
  void useTextureRenderer(RendererRef renderer);
  TextureEntry &storeTexture(const std::string &key, TexturePtr texture);
  TextureEntry &uploadTexture(RendererRef renderer, const std::string &id,
                              SurfacePtr surface);
  TextureEntry &cachedTexture(RendererRef renderer, const std::string &id,
                              float scale = 1.0f);
  AssetOverlay overlay;
  mutable std::mutex overlayMutex_;
  // Bumped whenever the overlay or caches are replaced; a decode that started
  // before the bump is discarded instead of staging stale art.
  std::atomic<std::uint64_t> cacheGeneration_{0};
  mutable std::deque<std::string> recentAudio_;
  mutable std::unordered_map<std::string, AudioClip> originalAudio_;
  mutable std::mutex debugAudioMutex_;
#ifndef __EMSCRIPTEN__
  std::unordered_map<std::string, SurfacePtr> prefetchedSurfaces_;
  mutable std::mutex prefetchMutex_;
#endif

public:
  // Keeps a texture resident across frames. An explicit cache reset or
  // renderer teardown invalidates the lease; it never owns the renderer.
  class TextureLease {
    friend class AssetProvider;
    std::shared_ptr<const TexturePtr> texture_;

    explicit TextureLease(std::shared_ptr<const TexturePtr> texture)
        : texture_(std::move(texture)) {}

  public:
    TextureLease() = default;
    SDL_Texture *get() const { return texture_ ? texture_->get() : nullptr; }
  };

  AssetProvider();
  virtual ~AssetProvider();
  AssetProvider(const AssetProvider &) = delete;
  AssetProvider &operator=(const AssetProvider &) = delete;

  virtual std::string name() const = 0;
  void setOverlay(const std::filesystem::path &directory);
  const std::filesystem::path &overlayDirectory() const {
    return overlay.root();
  }
  std::string overlayPath(const std::string &id) const;
  bool hasOverlay(const std::string &id) const;
  bool discardOverlay(const std::string &id);
  // Normalized provider-specific ID to use when creating an overlay file.
  std::string overlayWriteId(const std::string &id) const;

protected:
  virtual std::string overlayId(const std::string &id) const { return id; }
  virtual bool containsAsset(const std::string &) const = 0;
  virtual std::vector<Uint8> readAsset(const std::string &) const = 0;
  virtual bool containsOriginalAsset(const std::string &id) const {
    return containsAsset(id);
  }
  virtual std::vector<Uint8> readOriginalAsset(const std::string &id) const {
    return readAsset(id);
  }
  virtual std::vector<std::string> listAsset(const std::string &) const;
  virtual std::string localPathAsset(const std::string &) const;
  virtual SurfacePtr loadSurfaceAsset(const std::string &) const;
  virtual SurfacePtr loadFrameAsset(const std::string &, double) const;
  virtual AudioClip loadAudioAsset(const std::string &) const;
  virtual std::string decodeTextAsset(const std::string &id,
                                      const std::vector<Uint8> &bytes,
                                      const char *encoding) const;

public:
  bool contains(const std::string &id) const;
  bool contains(const std::string &id, AssetSource source) const;
  // Raw bytes of an asset; throws when it does not exist.
  std::vector<Uint8> read(const std::string &id) const;
  std::vector<Uint8> read(const std::string &id, AssetSource source) const;
  // Export exact source bytes (never decoded or re-encoded), including assets
  // inside virtual archives. Stream in chunks when the provider supports it.
  // The destination must not exist; partial files are removed on failure.
  std::uint64_t dumpAsset(const std::string &id,
                          const std::filesystem::path &destination,
                          AssetSource source = AssetSource::Effective) const;
  // BOM-aware UTF-8 text. Pass CP932, CP1252, UTF-16LE, etc. for BOM-less
  // legacy text. Raw read() does not perform text conversion.
  std::string loadTextUtf8(const std::string &id,
                           const char *encoding = "UTF-8",
                           AssetSource source = AssetSource::Effective) const;
  // Identifiers under a prefix, when the provider can enumerate them.
  std::vector<std::string> list(const std::string &prefix = {}) const;
  // A file streaming consumers may open directly; empty for in-memory assets.
  virtual std::string localPath(const std::string &id) const;
  std::string localPath(const std::string &id, AssetSource source) const;
  // Optional seekable source for archived/disc-backed media. Returning null
  // asks consumers to fall back to read(id), preserving providers that only
  // expose complete in-memory assets.
  virtual std::unique_ptr<AssetStream> openStream(const std::string &id) const;
  virtual std::unique_ptr<AssetStream>
  openOriginalStream(const std::string &id) const;
  std::unique_ptr<AssetStream> openStream(const std::string &id,
                                          AssetSource source) const;
  // Default decoders: browser first on WASM, then SDL (where applicable)
  // and FFmpeg for other formats it can probe.
  SurfacePtr loadSurface(const std::string &id) const;
  // Browser-first decode of already-in-memory picture bytes. Used by icons,
  // splash art and tools that do not go through a logical asset ID.
  static SurfacePtr decodePictureBytes(const std::vector<Uint8> &bytes);
  // Browser-first decode of already-in-memory audio bytes.
  static AudioClip decodeAudioBytes(const std::vector<Uint8> &bytes);
#ifndef __EMSCRIPTEN__
  // Decode on a worker and stage the surface for a later renderer-thread
  // stageTexture() call (native prefetch backend).
  void prefetchSurface(const std::string &id);
#endif
  // Moves a staged decode into `out`; called on the renderer thread.
  bool takePrefetchedSurface(const std::string &id, SurfacePtr &out);
  // `forceOriginal` bypasses the mounted engine overlay. This is primarily
  // useful to compare the retail voice with a live dubbing replacement.
  AudioClip loadAudio(const std::string &id, bool forceOriginal = false) const;
  AudioClip loadAudio(const std::string &id, AssetSource source) const;
  // Decode the game/archive asset while deliberately bypassing the mounted
  // overlay. Virtual archive IDs may supply their original through noteAudio.
  AudioClip loadOriginalAudio(const std::string &id) const;
  // Logical audio IDs recently requested by the running game. The debug
  // dubbing applet uses this engine-wide feed, including archive providers.
  void noteAudio(const std::string &id) const;
  void noteAudio(const std::string &id, const AudioClip &clip) const;
  std::vector<std::string> recentAudio() const;
  std::optional<AudioClip> originalAudio(const std::string &id) const;
  // The video frame shown at `seconds` (a picture for still images).
  SurfacePtr loadFrame(const std::string &id, double seconds) const;

  // Legacy borrowing API: the texture stays pinned until cache invalidation.
  SDL_Texture &texture(RendererRef renderer, const std::string &id);
  // Upload a picture decoded on a worker into this renderer's texture cache.
  // Must be called on the renderer thread.
  SDL_Texture &stageTexture(RendererRef renderer, const std::string &id,
                            SurfacePtr surface);
  // loadSurface(id) at `scale` x its size. With an upscaling pipeline whose
  // backend is enabled, scales above 1 go through it (Upscaling::scaled);
  // otherwise (or with nullptr) the picture is scaled linearly. Cached per
  // renderer, id and scale.
  SDL_Texture &texture(RendererRef renderer, const std::string &id, float scale,
                       Upscaling *upscaling);
  // For draw calls whose texture reference does not escape this frame.
  SDL_Texture &textureForFrame(RendererRef renderer, const std::string &id,
                               float scale = 1.0f,
                               Upscaling *upscaling = nullptr);
  TextureLease leaseTexture(RendererRef renderer, const std::string &id);
  // Call after SDL_RenderPresent(). The soft budget keeps the just-drawn
  // working set and all outstanding leases, even if they exceed the limit.
  // Zero disables eviction. All texture operations use the renderer thread.
  void setTextureBudget(std::uint64_t bytes) { textureBudget_ = bytes; }
  void completeTextureFrame();
  std::uint64_t cachedTextureBytes() const { return textureBytes_; }
  // CPU copy of the same scaled picture (RGBA32), not cached.
  SurfacePtr surface(RendererRef renderer, const std::string &id, float scale,
                     Upscaling *upscaling) const;
  // Explicitly drawn content can opt out of eager upscaling on upload.
  void setTextureUpscalePrewarm(bool enabled) noexcept {
    prewarmTextureUpscaling_ = enabled;
  }
  std::size_t cachedTextures() const;
  // Public read-only catalog of asset IDs (used by native prefetch seeding).
  std::vector<std::string> assetIds() const { return listAsset({}); }
  void clearCache();
};

// Plain files. Without a root, identifiers are paths as given (relative to the
// working directory). With a root, identifiers are relative to it and may not
// escape it.
class FileSystemAssetProvider : public AssetProvider {
  std::filesystem::path root;
  std::shared_ptr<Filesystem::Filesystem> mounted_;
  std::shared_ptr<Filesystem::Filesystem> fallback_;
  std::filesystem::path resolve(const std::string &id) const;

public:
  explicit FileSystemAssetProvider(std::filesystem::path root = {});
  explicit FileSystemAssetProvider(
      std::shared_ptr<Filesystem::Filesystem> mounted);
  const std::shared_ptr<Filesystem::Filesystem> &mounted() const {
    return mounted_;
  }
  const std::filesystem::path &getRoot() const;
  std::string name() const override;
  bool containsAsset(const std::string &id) const override;
  std::vector<Uint8> readAsset(const std::string &id) const override;
  std::vector<std::string>
  listAsset(const std::string &prefix = {}) const override;
  std::string localPathAsset(const std::string &id) const override;
  std::unique_ptr<AssetStream> openStream(const std::string &id) const override;
};

// Loose legacy data with case-insensitive, indexed names. Uses the same
// normalization, collision and symlink policy as overlays, but mounts exactly
// the supplied data directory (no overlay-folder discovery).
class IndexedFileSystemAssetProvider : public FileSystemAssetProvider {
  AssetOverlay index;

public:
  explicit IndexedFileSystemAssetProvider(const std::filesystem::path &root);
  explicit IndexedFileSystemAssetProvider(
      std::shared_ptr<Filesystem::Filesystem> mounted);
  bool containsAsset(const std::string &id) const override;
  std::vector<Uint8> readAsset(const std::string &id) const override;
  std::vector<std::string>
  listAsset(const std::string &prefix = {}) const override;
  std::string localPathAsset(const std::string &id) const override;
};

} // namespace Kotonoha
