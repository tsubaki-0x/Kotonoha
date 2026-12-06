#include <CrossDays/CrossDaysEnglishUiPrototype.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysUiCatalog.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace CrossDays;
namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

int CountBrightPixels(Kotonoha::RendererRef renderer) {
  Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&renderer, nullptr));
  Require(bool(px), "SDL_RenderReadPixels failed in M3B UI test");
  int count = 0;
  for (int y = 0; y < px->h; ++y) {
    for (int x = 0; x < px->w; ++x) {
      Uint8 r = 0, g = 0, b = 0, a = 0;
      SDL_ReadSurfacePixel(px.get(), x, y, &r, &g, &b, &a);
      if (r > 180 && g > 180 && b > 180)
        ++count;
    }
  }
  return count;
}

} // namespace

int main() {
  try {
    // 1. UI Catalog independence (REQ-001 vs REQ-004)
    CrossDaysUiCatalog catalog;
    CrossDaysLocalization narrative;
    Require(catalog.Locale() == "en" && !narrative.HasNarrativeTranslation(),
            "Default must be English UI + canonical Japanese narrative");
    Require(catalog.Text("ui.title.options") == "Options" &&
                catalog.Text("ui.title.exit") == "Exit",
            "English UI strings mismatch");
    catalog.SetLocale("pt-BR");
    Require(catalog.Text("ui.title.options") == "Opções" &&
                !narrative.HasNarrativeTranslation(),
            "Switching UI locale leaked into narrative translation");
    catalog.SetLocale("es");
    Require(catalog.Text("ui.title.options") == "Opciones",
            "Spanish UI hook failed");
    catalog.SetLocale("en");

    // 2. Headless Engine + English UI Prototype FSM & AudioMixer integration
    Kotonoha::EngineOptions options;
    options.rendererOverride = "software";
    options.persistSettings = false;
    options.subtitleStylePath =
        (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass")
            .string();
    Kotonoha::Runtime runtime("Cross Days A4-M3B English UI QA", "1",
                              "org.kotonoha.crossdays.m3b-test");
    Kotonoha::Engine engine(runtime, options);

    CrossDaysEnglishUiPrototype ui(engine, nullptr);
    auto &renderer = engine.GetRenderer();

    // Render Title and verify actual text/button pixels drawn.
    Require(ui.CurrentMode() == UiScreenMode::Title, "Initial mode != Title");
    ui.Render(renderer);
    Require(CountBrightPixels(renderer) > 1000,
            "Title English UI drew insufficient visible pixels");

    // Explicit mock handling for Load / Replay (never faked as real).
    const auto loadAct = ui.TriggerAction("title.load");
    Require(loadAct.kind == UiActionKind::MockNotImplemented && loadAct.isMock,
            "Title Load must report explicit MockNotImplemented");
    const auto replayAct = ui.TriggerAction("title.replay");
    Require(replayAct.kind == UiActionKind::MockNotImplemented &&
                replayAct.isMock,
            "Title Replay must report explicit MockNotImplemented");

    // Navigate Title -> Options -> adjust volumes/mute -> verify AudioMixer!
    Require(ui.TriggerAction("title.options").nextMode == UiScreenMode::Options,
            "Title -> Options transition failed");
    ui.Render(renderer);
    Require(CountBrightPixels(renderer) > 1000,
            "Options English UI drew insufficient visible pixels");

    const float prevBgm = ui.Options().bgmVolume;
    ui.TriggerAction("opt.bgm_step");
    Require(std::abs(engine.GetAudio().channel("bgm")->getVolume() -
                     ui.Options().bgmVolume) < 1e-4f &&
                ui.Options().bgmVolume != prevBgm,
            "Options BGM volume did not propagate to Kotonoha::AudioMixer");

    ui.TriggerAction("opt.toggle_mute");
    Require(engine.GetAudio().isMasterMuted(),
            "Options mute toggle did not propagate to AudioMixer");
    ui.TriggerAction("opt.toggle_mute");
    Require(!engine.GetAudio().isMasterMuted(),
            "Options unmute toggle did not propagate to AudioMixer");

    // Return Options -> Title
    Require(ui.TriggerAction("opt.back").nextMode == UiScreenMode::Title,
            "Options -> Title return failed");

    // Enter scene prototype with MenuBar -> test MenuBar mocks + navigation!
    Require(ui.TriggerAction("title.new_game").nextMode ==
                UiScreenMode::InSceneWithMenuBar,
            "Title -> InSceneWithMenuBar transition failed");
    ui.Render(renderer);
    Require(CountBrightPixels(renderer) > 500,
            "MenuBar English UI drew insufficient visible pixels");
    Require(ui.TriggerAction("menubar.save").isMock &&
                ui.TriggerAction("menubar.routemap").isMock,
            "MenuBar Save/RouteMap must report explicit mock status");

    // MenuBar -> ExitConfirm -> No (returns to InSceneWithMenuBar)
    Require(ui.TriggerAction("menubar.exit").nextMode ==
                UiScreenMode::ExitConfirm,
            "MenuBar -> ExitConfirm transition failed");
    ui.Render(renderer);
    Require(CountBrightPixels(renderer) > 500,
            "ExitConfirm English UI drew insufficient visible pixels");
    Require(ui.TriggerAction("exit.no").nextMode ==
                UiScreenMode::InSceneWithMenuBar,
            "ExitConfirm No did not return to previous screen");

    // MenuBar -> Title -> ExitConfirm -> Yes -> ExitConfirmed
    Require(ui.TriggerAction("menubar.title").nextMode == UiScreenMode::Title,
            "MenuBar -> Title failed");
    Require(ui.TriggerAction("title.exit").nextMode ==
                UiScreenMode::ExitConfirm,
            "Title -> ExitConfirm failed");
    Require(ui.TriggerAction("exit.yes").nextMode ==
                UiScreenMode::ExitConfirmed,
            "ExitConfirm Yes did not reach ExitConfirmed");

    std::cout << "CrossDaysM3BTests PASS (UI catalog, Title/Options/Exit/MenuBar "
                 "FSM, AudioMixer propagation, explicit mocks, pixel render)\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDaysM3BTests FAIL: " << ex.what() << "\n";
    return 1;
  }
}
