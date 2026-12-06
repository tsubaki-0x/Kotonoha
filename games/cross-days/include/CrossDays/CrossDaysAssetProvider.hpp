#pragma once

#include <CrossDays/CrossDaysEnglishPatchLayer.hpp>
#include <CrossDays/CrossDaysGpkStore.hpp>
#include <Kotonoha/Filesystem/IMount.hpp>
#include <Kotonoha/core/AssetProvider.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace CrossDays {

// Kotonoha::AssetProvider backed by CrossDaysGpkStore (21 original retail GPKs
// in read-only mode, Windows DirectoryMount or Android SAF IMount).
// Supports full reads, partial range reads, and seekable RAW streaming.
class CrossDaysAssetProvider final : public Kotonoha::AssetProvider {
public:
  explicit CrossDaysAssetProvider(std::shared_ptr<CrossDaysGpkStore> store);

  static std::unique_ptr<CrossDaysAssetProvider>
  CreateFromRetailDirectory(const std::filesystem::path &gameOrPacksRoot,
                            StkPidxError *error,
                            const StkPidxFormatConfig &config =
                                MakeCrossDaysPidxConfig());

  static std::unique_ptr<CrossDaysAssetProvider>
  CreateFromMount(std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
                  std::string_view packsDirectory, StkPidxError *error,
                  const StkPidxFormatConfig &config =
                      MakeCrossDaysPidxConfig());

  std::string name() const override { return "CrossDaysGPK"; }

  const CrossDaysGpkStore &store() const noexcept { return *store_; }

  // Attaches an optional read-only Layer 2 English patch (Ex01.gpk) on top of
  // Layer 1 (the 21 untouched retail GPKs). Precedence: Layer 2 -> Layer 1.
  void AttachEnglishPatchLayer(
      std::shared_ptr<CrossDaysEnglishPatchLayer> patchLayer);
  void SetEnglishPatchEnabled(bool enabled);
  bool IsEnglishPatchActive() const noexcept {
    return patchLayer_ != nullptr && patchLayer_->IsEnabled();
  }
  std::shared_ptr<const CrossDaysEnglishPatchLayer>
  EnglishPatchLayer() const noexcept {
    return patchLayer_;
  }
  CrossDaysAssetLayerResolution ResolveLayer(std::string_view id) const;

  bool readRange(std::string_view id, std::uint64_t offset, std::size_t count,
                 std::vector<std::uint8_t> *out, StkPidxError *error) const;

  std::unique_ptr<Kotonoha::AssetStream>
  openStream(const std::string &id) const override;
  std::unique_ptr<Kotonoha::AssetStream>
  openOriginalStream(const std::string &id) const override;

protected:
  bool containsAsset(const std::string &id) const override;
  std::vector<Uint8> readAsset(const std::string &id) const override;
  bool containsOriginalAsset(const std::string &id) const override;
  std::vector<Uint8> readOriginalAsset(const std::string &id) const override;
  std::vector<std::string> listAsset(const std::string &prefix) const override;

private:
  std::shared_ptr<CrossDaysGpkStore> store_;
  std::shared_ptr<CrossDaysEnglishPatchLayer> patchLayer_;
};

} // namespace CrossDays
