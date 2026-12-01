#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/RenderVSyncPolicy.hpp>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace Kotonoha;

void require(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(std::string(message) + ": " + SDL_GetError());
}

struct TemporaryDirectory {
  std::filesystem::path path =
      std::filesystem::temp_directory_path() /
      ("kotonoha-pending-restart-" +
       std::to_string(SDL_GetPerformanceCounter()));
  TemporaryDirectory() { std::filesystem::create_directory(path); }
  ~TemporaryDirectory() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
};

class PendingRestartRuntime final : public Runtime {
public:
  PendingRestartRuntime()
      : Runtime("Pending restart tests", "1", "org.kotonoha.pending") {}
};

EngineSettings makePendingSettings(const EngineSettings &original) {
  auto pending = original;
  pending.renderer = original.renderer == "metal" ? "opengl" : "metal";
  pending.renderScale = 0.75f;
#if KOTONOHA_ENABLE_UPSCALER
  pending.upscaling.backend = UpscaleBackend::MetalFX;
  pending.upscaling.factor = 1.5f;
#endif
  return pending;
}

void requirePendingSettings(const EngineSettings &persisted,
                            const EngineSettings &expected,
                            const char *message) {
  require(persisted.renderer == expected.renderer &&
              std::abs(persisted.renderScale - expected.renderScale) < 0.001f &&
              std::abs(persisted.masterVolume - expected.masterVolume) <
                  0.001f,
          message);
#if KOTONOHA_ENABLE_UPSCALER
  require(persisted.upscaling.backend == expected.upscaling.backend &&
              std::abs(persisted.upscaling.factor -
                       expected.upscaling.factor) < 0.001f,
          message);
#endif
}

void testPendingMutatorRollback(Engine &engine,
                                const std::filesystem::path &settingsPath,
                                bool &failAfterPublish) {
  const auto original = engine.GetSettings();
  const auto pending = makePendingSettings(original);
  engine.saveSettings();

  failAfterPublish = true;
  bool setFailed = false;
  try {
    engine.setPendingRestartSettings(pending);
  } catch (const std::exception &) {
    setFailed = true;
  }
  require(setFailed, "SET reports a post-publication durability failure");
  engine.saveSettings();
  requirePendingSettings(EngineSettings::load(settingsPath.string()), original,
                         "Failed SET restores the previous no-pending state on disk and in memory");

  engine.setPendingRestartSettings(pending);
  failAfterPublish = true;
  bool clearFailed = false;
  try {
    engine.clearPendingRestartSettings();
  } catch (const std::exception &) {
    clearFailed = true;
  }
  require(clearFailed, "CLEAR reports a post-publication durability failure");
  engine.saveSettings();
  requirePendingSettings(EngineSettings::load(settingsPath.string()), pending,
                         "Failed CLEAR restores the previous pending state on disk and in memory");

  engine.clearPendingRestartSettings();
  requirePendingSettings(EngineSettings::load(settingsPath.string()), original,
                         "Successful CLEAR persists the live settings");
}

void testLiveAndPendingSetRollback(Engine &engine,
                                  const std::filesystem::path &settingsPath,
                                  bool &failAfterPublish) {
  const auto original = engine.GetSettings();
  const auto previousPending = makePendingSettings(original);
  engine.setPendingRestartSettings(previousPending);

  auto live = original;
  live.masterVolume = original.masterVolume < 0.5f ? 0.75f : 0.25f;
  auto attemptedPending = previousPending;
  attemptedPending.renderScale = 0.5f;
  attemptedPending.upscaling.factor = 2.0f;

  // Reproduce macOS Display Options APPLY: live window-independent settings
  // are applied first, then a deferred renderer choice is persisted. If that
  // SET reports a post-publication failure, both layers must roll back.
  failAfterPublish = true;
  bool setFailed = false;
  try {
    engine.applySettingsAndSetPendingRestart(live, attemptedPending);
  } catch (const std::exception &) {
    setFailed = true;
  }
  require(setFailed,
          "Combined live+pending APPLY reports a post-publication SET failure");
  require(std::abs(engine.GetSettings().masterVolume - original.masterVolume) <
              0.001f,
          "Combined live+pending APPLY restores the previous live settings");

  const auto restored = EngineSettings::load(settingsPath.string());
  requirePendingSettings(
      restored, previousPending,
      "Failed combined APPLY restores the previous pending renderer state on disk");
  require(std::abs(restored.masterVolume - original.masterVolume) < 0.001f,
          "Failed combined APPLY restores the previous live settings on disk");
  engine.saveSettings();
  const auto restoredAfterResave = EngineSettings::load(settingsPath.string());
  requirePendingSettings(
      restoredAfterResave, previousPending,
      "Failed combined APPLY also restores the previous pending state in memory");

  engine.clearPendingRestartSettings();
  engine.applySettings(original, false);
  engine.saveSettings();
}

void testSaveFailureRollback(Engine &engine,
                             const std::filesystem::path &settingsPath,
                             bool &failAfterPublish) {
  const auto original = engine.GetSettings();
  engine.saveSettings();

  const auto pending = makePendingSettings(original);
  engine.setPendingRestartSettings(pending);

  const auto savedPending = EngineSettings::load(settingsPath.string());
  require(savedPending.renderer == pending.renderer &&
              std::abs(savedPending.renderScale - pending.renderScale) < 0.001f,
          "Pending renderer and render scale are persisted before APPLY");

  auto desired = original;
  desired.masterVolume = original.masterVolume < 0.5f ? 0.75f : 0.25f;

  // Simulate the AtomicFile contract's post-publication durability error:
  // the first writer publishes the new JSON and then reports failure. APPLY
  // must rewrite the previous live+pending state before returning the error.
  failAfterPublish = true;
  bool postPublishFailed = false;
  try {
    engine.applySettingsAndClearPendingRestart(desired);
  } catch (const std::exception &) {
    postPublishFailed = true;
  }
  require(postPublishFailed,
          "APPLY reports a post-publication durability failure");
  require(std::abs(engine.GetSettings().masterVolume - original.masterVolume) <
              0.001f,
          "Post-publication failure restores the previous live settings");
  const auto restoredAfterPublishFailure =
      EngineSettings::load(settingsPath.string());
  requirePendingSettings(restoredAfterPublishFailure, pending,
                         "Post-publication failure rewrites the previous pending renderer state to disk");
  require(std::abs(restoredAfterPublishFailure.masterVolume -
                   original.masterVolume) < 0.001f,
          "Post-publication failure restores the previous live settings on disk");

  // Also cover a failure before publication, where the first and rollback
  // writes both fail until the destination is repaired.
  auto backup = settingsPath;
  backup += ".backup";
  std::filesystem::rename(settingsPath, backup);
  std::filesystem::create_directory(settingsPath);
  bool saveFailed = false;
  try {
    engine.applySettingsAndClearPendingRestart(desired);
  } catch (const std::exception &) {
    saveFailed = true;
  }
  require(saveFailed, "APPLY reports a settings persistence failure");
  require(std::abs(engine.GetSettings().masterVolume - original.masterVolume) <
              0.001f,
          "Failed APPLY restores the previous live settings");

  std::filesystem::remove_all(settingsPath);
  std::filesystem::rename(backup, settingsPath);
  engine.saveSettings();
  const auto restoredPending = EngineSettings::load(settingsPath.string());
  require(restoredPending.renderer == pending.renderer &&
              std::abs(restoredPending.renderScale - pending.renderScale) <
                  0.001f,
          "Failed APPLY restores the previously pending renderer choice");
#if KOTONOHA_ENABLE_UPSCALER
  require(restoredPending.upscaling.backend == pending.upscaling.backend &&
              std::abs(restoredPending.upscaling.factor -
                       pending.upscaling.factor) < 0.001f,
          "Failed APPLY restores the pending upscaler and factor");
#endif

  // The successful path must clear the pending override and persist the live
  // values. It must also persist when there was no pending override at all.
  engine.applySettingsAndClearPendingRestart(desired);
  auto applied = EngineSettings::load(settingsPath.string());
  require(applied.renderer == original.renderer &&
              std::abs(applied.masterVolume - desired.masterVolume) < 0.001f &&
              std::abs(applied.renderScale - original.renderScale) < 0.001f,
          "Successful APPLY persists live settings after clearing pending state");

  auto withoutPending = engine.GetSettings();
  withoutPending.masterVolume =
      desired.masterVolume < 0.5f ? 0.8f : 0.2f;
  engine.applySettingsAndClearPendingRestart(withoutPending);
  applied = EngineSettings::load(settingsPath.string());
  require(std::abs(applied.masterVolume - withoutPending.masterVolume) <
              0.001f,
          "APPLY persists settings even when no renderer restart is pending");

  engine.applySettings(original, false);
  engine.saveSettings();
}

void testVSyncApplyPolicy() {
  require(!ShouldApplyRenderVSync("software", 0, false, false, true),
          "Unchanged macOS software VSync does not need a setter call");
  require(ShouldApplyRenderVSync("software", 0, false, true, true),
          "macOS software VSync OFF is forced after an ON selection despite a stale zero query");
  require(ShouldApplyRenderVSync("software", 0, true, false, true),
          "macOS software VSync ON is forced when the setting changes");
  require(!ShouldApplyRenderVSync("software", 0, false, true, false),
          "Other platforms continue to trust the renderer's reported VSync");
  require(ShouldApplyRenderVSync("metal", 0, true, false, true),
          "Metal renderer still applies a reported VSync mismatch");
}
} // namespace

int main() {
  try {
    TemporaryDirectory temporary;
    PendingRestartRuntime runtime;
    EngineOptions options;
    options.settingsPath = (temporary.path / "settings.json").string();
    bool failAfterPublish = false;
    const auto settingsPath = std::filesystem::path(options.settingsPath);
    options.settingsWriterForTesting =
        [settingsPath, &failAfterPublish](const EngineSettings &value) {
          value.save(settingsPath.string());
          if (failAfterPublish) {
            failAfterPublish = false;
            throw std::runtime_error(
                "Simulated post-publication settings durability error");
          }
        };
    Engine engine(runtime, options);
    SDL_HideWindow(&engine.GetWindow());
    testVSyncApplyPolicy();
    testPendingMutatorRollback(engine, settingsPath, failAfterPublish);
    testLiveAndPendingSetRollback(engine, settingsPath, failAfterPublish);
    testSaveFailureRollback(engine, settingsPath, failAfterPublish);
    std::cout << "Pending renderer/display settings transaction tests passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "Pending restart tests: " << error.what() << '\n';
    return 1;
  }
}
