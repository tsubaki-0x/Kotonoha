#include <CrossDays/CrossDaysAssetProvider.hpp>

#include <stdexcept>

namespace CrossDays {

CrossDaysAssetProvider::CrossDaysAssetProvider(
    std::shared_ptr<CrossDaysGpkStore> store)
    : store_(std::move(store)) {
  setTextureUpscalePrewarm(false);
  if (!store_ || !store_->IsOpen()) {
    throw std::invalid_argument(
        "CrossDaysAssetProvider requires an open CrossDaysGpkStore");
  }
}

std::unique_ptr<CrossDaysAssetProvider>
CrossDaysAssetProvider::CreateFromRetailDirectory(
    const std::filesystem::path &gameOrPacksRoot, StkPidxError *error,
    const StkPidxFormatConfig &config) {
  auto store = std::make_shared<CrossDaysGpkStore>();
  if (!store->OpenRetailDirectory(gameOrPacksRoot, error, config))
    return {};
  return std::make_unique<CrossDaysAssetProvider>(std::move(store));
}

std::unique_ptr<CrossDaysAssetProvider> CrossDaysAssetProvider::CreateFromMount(
    std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
    std::string_view packsDirectory, StkPidxError *error,
    const StkPidxFormatConfig &config) {
  auto store = std::make_shared<CrossDaysGpkStore>();
  if (!store->OpenRetailMount(std::move(mount), packsDirectory, error, config))
    return {};
  return std::make_unique<CrossDaysAssetProvider>(std::move(store));
}

void CrossDaysAssetProvider::AttachEnglishPatchLayer(
    std::shared_ptr<CrossDaysEnglishPatchLayer> patchLayer) {
  patchLayer_ = std::move(patchLayer);
  clearCache();
}

void CrossDaysAssetProvider::SetEnglishPatchEnabled(bool enabled) {
  if (patchLayer_ && patchLayer_->IsEnabled() != enabled) {
    patchLayer_->SetEnabled(enabled);
    clearCache();
  }
}

CrossDaysAssetLayerResolution
CrossDaysAssetProvider::ResolveLayer(std::string_view id) const {
  CrossDaysAssetLayerResolution res;
  std::string patchEntry;
  if (patchLayer_ && patchLayer_->HasMappedEntry(id, &patchEntry)) {
    res.layer = 2;
    res.sourceArchive = patchLayer_->SourceArchiveLabel();
    res.sourceEntryPath = std::move(patchEntry);
    return res;
  }
  CrossDaysAssetLocation loc;
  if (store_->Lookup(id, &loc, nullptr)) {
    res.layer = 1;
    res.sourceArchive = store_->Packs()[loc.packIndex].descriptor.filename;
    res.sourceEntryPath = loc.canonicalLogicalPath;
    return res;
  }
  res.layer = 0;
  return res;
}

bool CrossDaysAssetProvider::readRange(std::string_view id,
                                       std::uint64_t offset, std::size_t count,
                                       std::vector<std::uint8_t> *out,
                                       StkPidxError *error) const {
  if (patchLayer_ && patchLayer_->HasMappedEntry(id)) {
    return patchLayer_->ReadRange(id, offset, count, out, error);
  }
  return store_->ReadRange(id, offset, count, out, error);
}

std::unique_ptr<Kotonoha::AssetStream>
CrossDaysAssetProvider::openStream(const std::string &id) const {
  if (hasOverlay(id))
    return Kotonoha::AssetProvider::openStream(id);
  if (patchLayer_ && patchLayer_->HasMappedEntry(id)) {
    StkPidxError ignore;
    return patchLayer_->OpenStream(id, &ignore);
  }
  return openOriginalStream(id);
}

std::unique_ptr<Kotonoha::AssetStream>
CrossDaysAssetProvider::openOriginalStream(const std::string &id) const {
  StkPidxError ignore;
  return store_->OpenStream(id, &ignore);
}

bool CrossDaysAssetProvider::containsAsset(const std::string &id) const {
  if (patchLayer_ && patchLayer_->HasMappedEntry(id))
    return true;
  return store_->Lookup(id, nullptr, nullptr);
}

std::vector<Uint8>
CrossDaysAssetProvider::readAsset(const std::string &id) const {
  std::vector<std::uint8_t> bytes;
  StkPidxError error;
  if (patchLayer_ && patchLayer_->HasMappedEntry(id)) {
    if (!patchLayer_->Read(id, &bytes, &error)) {
      throw std::runtime_error("CrossDaysAssetProvider::read[Layer2](" + id +
                               "): " + error.message);
    }
    return bytes;
  }
  if (!store_->Read(id, &bytes, &error)) {
    throw std::runtime_error("CrossDaysAssetProvider::read(" + id +
                             "): " + error.message);
  }
  return bytes;
}

bool CrossDaysAssetProvider::containsOriginalAsset(
    const std::string &id) const {
  return store_->Lookup(id, nullptr, nullptr);
}

std::vector<Uint8>
CrossDaysAssetProvider::readOriginalAsset(const std::string &id) const {
  std::vector<std::uint8_t> bytes;
  StkPidxError error;
  if (!store_->Read(id, &bytes, &error)) {
    throw std::runtime_error("CrossDaysAssetProvider::readOriginal(" + id +
                             "): " + error.message);
  }
  return bytes;
}

std::vector<std::string>
CrossDaysAssetProvider::listAsset(const std::string &prefix) const {
  return store_->List(prefix);
}

} // namespace CrossDays
