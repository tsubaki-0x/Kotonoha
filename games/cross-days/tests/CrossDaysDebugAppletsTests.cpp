#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Log.hpp>
#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/core/UI.hpp>
#include <Kotonoha/debug/DebugOverlay.hpp>
#include <Kotonoha/components/ForcedSubtitleRenderer.hpp>
#include <Kotonoha/parsers/KtrfTyped.h>
#include <SDL3/SDL.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <fstream>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <iterator>
#include <cstdint>

namespace fs = std::filesystem;
void check(bool ok, const char *what) {
  if (!ok) throw std::runtime_error(what);
  std::cout << "[PASS] " << what << std::endl;
}
std::vector<Uint8> fileBytes(const fs::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) throw std::runtime_error("Cannot read test file");
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
// Swap two actual NODE resource references, not IDs or transitions. The
// rebuilt fixture reuses physical node indices for different retail ORS.
void writeRemappedGraph(const Kotonoha_KtrfDocument &doc, std::uint32_t a,
                        std::uint32_t b, const fs::path &output) {
  Kotonoha_KtrfNode na{}, nb{};
  Kotonoha_KtrfError error{};
  if (!Kotonoha_KtrfGetNode(&doc,a,&na,&error) ||
      !Kotonoha_KtrfGetNode(&doc,b,&nb,&error) ||
      na.resource_count!=1 || nb.resource_count!=1)
    throw std::runtime_error("Invalid remap fixture nodes");
  const auto *node=Kotonoha_KtrfFindSection(&doc,"NODE");
  std::vector<Uint8> payload(node->payload,node->payload+node->stored_size);
  const auto pool=24u+32u*node->item_count; // validated NODE pool6 layout
  const auto offA=pool+4u*na.resource_start, offB=pool+4u*nb.resource_start;
  if (offA+4>payload.size() || offB+4>payload.size() || offA==offB)
    throw std::runtime_error("Invalid remap fixture offsets");
  std::swap_ranges(payload.begin()+offA,payload.begin()+offA+4,payload.begin()+offB);
  std::vector<Kotonoha_KtrfSection> sections(doc.sections,doc.sections+doc.section_count);
  for (auto &section:sections)
    if (std::string(section.type,4)=="NODE") section.payload=payload.data();
  Kotonoha_KtrfDocument built{};
  struct Cleanup { Kotonoha_KtrfDocument *doc; ~Cleanup(){Kotonoha_KtrfClean(doc);} } cleanup{&built};
  if (!Kotonoha_KtrfBuild(sections.data(),static_cast<std::uint32_t>(sections.size()),&built,&error))
    throw std::runtime_error(error.message);
  std::ofstream file(output,std::ios::binary);
  file.write(reinterpret_cast<const char *>(built.bytes),static_cast<std::streamsize>(built.size));
  if (!file) throw std::runtime_error("Cannot write remap fixture");
}
// A short synthetic mono PCM WAV, deliberately different from retail voice.
void writeOverlayVoice(const fs::path &path) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  auto le = [&](std::uint32_t n, int count) {
    for (int i=0;i<count;++i) out.put(static_cast<char>((n >> (8*i)) & 255));
  };
  const std::uint32_t samples=800;
  out.write("RIFF",4); le(36+samples*2,4); out.write("WAVEfmt ",8);
  le(16,4); le(1,2); le(1,2); le(8000,4); le(16000,4); le(2,2); le(16,2);
  out.write("data",4); le(samples*2,4);
  for (std::uint32_t i=0;i<samples;++i) le(i%2 ? 1024 : 64512,2);
  if (!out) throw std::runtime_error("Cannot write synthetic overlay voice");
}
int main() {
  const auto root = fs::temp_directory_path() /
      ("cross_days_applets_" + std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(root / "docs");
  fs::create_directories(root / "cfg");
  try {
    CrossDays::CrossDaysLaunchConfig cfg;
    const char *packs = std::getenv("CROSS_DAYS_TEST_PACKS");
    cfg.packsDir = packs ? fs::path(packs) : fs::path(R"(D:\Cross Days - Retail Limpo\Packs)");
    cfg.ktrfPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
    cfg.stylesAssPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
    cfg.documentsDir = root / "docs";
    cfg.configDir = root / "cfg";
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;
    Kotonoha::EngineOptions opts;
    opts.assetOverlaySpecified = true;
    opts.settingsPath = (root / "cfg" / "engine-settings.json").string();
    opts.persistSettings = false;
    fs::create_directories(root / "forced_subtitles");
    opts.forcedSubtitlesPath = (root / "forced_subtitles").string();
    const bool gpu = std::getenv("CROSS_DAYS_TEST_OPENGL") != nullptr;
    opts.rendererOverride = gpu ? "opengl" : "software";
    opts.subtitleStylePath = cfg.stylesAssPath.string();
    CrossDays::CrossDaysGameRuntime rt(cfg);
    {
      Kotonoha::Engine engine(rt, opts);
      struct Shutdown { CrossDays::CrossDaysGameRuntime &r; ~Shutdown(){r.Shutdown();} } shutdown{rt};
      auto key = [&](SDL_Keycode code) {
        SDL_Event ev{};
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.key = code;
        ev.key.windowID = SDL_GetWindowID(&engine.GetWindow());
        CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &ev);
      };
      check(rt.GetState() == Kotonoha::GameState::Menu, "Title reports engine Menu state");
      // L-0140: a cold menu upload must not execute the upscaler, and the
      // original pixels must be identical with the factor enabled/disabled.
      {
        auto &r=engine.GetRenderer();
        auto &assets=engine.GetAssets();
        auto draft=engine.GetSettings();
        check(rt.TriggerCommand("title.options"),"Open native menu for upscale isolation");
        Kotonoha::TexturePtr target(SDL_CreateTexture(&r,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,1280,720));
        check(bool(target),"Menu/ABC pixel fixture target");
        const auto capture=[&] {
          Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&r,nullptr));
          if(!px) throw std::runtime_error(SDL_GetError());
          Kotonoha::SurfacePtr rgba(SDL_ConvertSurface(px.get(),SDL_PIXELFORMAT_RGBA32));
          if(!rgba) throw std::runtime_error(SDL_GetError());
          const auto *data=static_cast<const Uint8 *>(rgba->pixels);
          return std::vector<Uint8>(data,data+rgba->pitch*rgba->h);
        };
        const auto menuPixels=[&] {
          assets.clearCache();
          check(SDL_SetRenderTarget(&r,target.get()),"Set cold native menu target");
          SDL_SetRenderLogicalPresentation(&r,1280,720,SDL_LOGICAL_PRESENTATION_STRETCH);
          rt.render(r,1);
          auto &menu=assets.texture(r,"System/OPTION/OPTION.PNG");
          check(SDL_GetPointerProperty(SDL_GetTextureProperties(&menu),"kotonoha.upscale-cache",nullptr)==nullptr,
                "Menu source texture never enters shader cache");
          auto result=capture();
          SDL_SetRenderTarget(&r,nullptr);
          return result;
        };
        const auto baseline=menuPixels();
        draft.upscaling.backend=gpu ? Kotonoha::UpscaleBackend::MPV : Kotonoha::UpscaleBackend::Linear;
        draft.upscaling.factor=2;
        if(gpu) draft.upscaling.shaderFiles=Kotonoha::UpscaleShaderFileList({
          Kotonoha::FileResolver::engineAsset(fs::path("Anime4K")/"Anime4K_Upscale_Original_x2.glsl").string()});
        engine.applySettings(draft,false);
        Kotonoha::Log::clear();
        check(baseline==menuPixels(),"Native menu pixels identical with upscale ON/OFF");
        const auto noShaderInit=[] {
          const auto logs=Kotonoha::Log::entries();
          return std::none_of(logs.begin(),logs.end(),[](const auto &e){
            return e.message.find("custom GLSL initialized")!=std::string::npos ||
                   e.message.find("MPVCompatibleUpscaler preset")!=std::string::npos;
          });
        };
        check(noShaderInit(),"Cold menu does not initialize the GLSL pipeline");
        // Boot video passes the same explicit allowUpscaling=false flag.
        {
          const std::string opening="System/SYSTEM/CROSSDAYSOP.WMV";
          check(assets.contains(opening),"Retail opening fixture exists");
          Kotonoha::MediaPlayer player(engine.GetAudio());
          player.open(assets,opening,false,"movie");
          player.update(r,0.25);
          check(player.hasVideoFrame(),"Decode real opening video");
          SDL_SetRenderTarget(&r,target.get());
          const SDL_FRect full{0,0,1280,720};
          player.render(r,full,nullptr,false,false);
          SDL_SetRenderTarget(&r,nullptr);
          check(noShaderInit(),"Opening video bypasses shader pipeline");
          player.stop();
        }
        check(rt.TriggerCommand("nav.close"),"Close native menu");
        CrossDays::CrossDaysAbcMouthController abc;
        const std::string bg="Event01/01-00/01-00-A00/01-00-A00-014.PNG";
        abc.SetActiveBackground(bg);
        check(abc.BindVoiceWithEnvelope(assets,"YUU","qa",0,std::vector<std::uint8_t>(30,1)),
              "Bind real retail ABC triple");
        const SDL_FRect full{0,0,1280,720};
        check(SDL_SetRenderTarget(&r,target.get()),"Set ABC capture target");
        SDL_SetRenderLogicalPresentation(&r,1280,720,SDL_LOGICAL_PRESENTATION_STRETCH);
        SDL_SetRenderScale(&r,1,1);
        SDL_SetRenderViewport(&r,nullptr);
        SDL_SetRenderClipRect(&r,nullptr);
        const auto abcPixels=[&] {
          SDL_SetRenderDrawColor(&r,0,0,0,255);
          SDL_RenderClear(&r);
          abc.RenderBackground(r,assets,bg,full,engine.GetUpscaler());
          check(SDL_GetRenderTarget(&r)==target.get(),"ABC restores parent target");
          auto &base=assets.texture(r,bg);
          check(SDL_GetPointerProperty(SDL_GetTextureProperties(&base),"kotonoha.upscale-cache",nullptr)==nullptr,
                "ABC base stays unfiltered");
          for(const auto &slot:abc.Slots()) {
            auto &mouth=assets.texture(r,slot.triple.assetIds[static_cast<size_t>(slot.currentFrame)]);
            check(SDL_GetPointerProperty(SDL_GetTextureProperties(&mouth),"kotonoha.upscale-cache",nullptr)==nullptr,
                  "ABC mouth stays unfiltered");
          }
          return capture();
        };
        auto pixelsA=abcPixels();
        const auto serialA=abc.CompositionSerial();
        check(pixelsA==abcPixels() && serialA==abc.CompositionSerial(),
              "Unchanged ABC frame reuses composite serial and pixels");
        abc.Update(0,false,1);
        auto pixelsB=abcPixels();
        check(abc.CompositionSerial()>serialA && pixelsA!=pixelsB,"ABC A->B invalidates composed pixels");
        const auto serialB=abc.CompositionSerial();
        abc.Update(3,false,1);
        auto pixelsC=abcPixels();
        check(abc.CompositionSerial()>serialB && pixelsB!=pixelsC && pixelsA!=pixelsC,
              "ABC B->C invalidates composed pixels");
        const auto serialC=abc.CompositionSerial();
        abc.Update(6,true,1);
        check(pixelsC==abcPixels() && abc.CompositionSerial()==serialC,
              "Paused ABC keeps identical composited frame");
        abc.UnbindVoice("YUU");
        check(pixelsA==abcPixels(),"Unbind returns to original A frame without ghosting");
        const auto beforeReload=abc.CompositionSerial();
        assets.clearCache();
        check(pixelsA==abcPixels() && abc.CompositionSerial()>beforeReload,
              "Asset-cache reload invalidates composed texture identity");
        if(gpu) {
          const auto logs=Kotonoha::Log::entries();
          check(std::any_of(logs.begin(),logs.end(),[](const auto &e){
            return e.message.find("custom GLSL initialized")!=std::string::npos;
          }),"Actual ABC composite initializes custom GLSL");
          check(std::none_of(logs.begin(),logs.end(),[](const auto &e){
            return e.message.find("ABC composite fallback")!=std::string::npos ||
                   e.message.find("Cannot upscale texture")!=std::string::npos;
          }),"ABC composite has no texture fallback");
        }
        SDL_SetRenderTarget(&r,nullptr);
        draft.upscaling={};
        engine.applySettings(draft,false);
      }

      int shaderReferences=0;
      for (const auto preset : Kotonoha::UpscalePresets()) {
        for (const auto &file : Kotonoha::UpscalePresetShaderFiles(preset)) {
          const auto path = Kotonoha::FileResolver::engineAsset(
              fs::path(Kotonoha::UpscalePresetIsAnime4K(preset) ? "Anime4K" : "ArtCNN") / file);
          if (!fs::is_regular_file(path) || !fs::file_size(path))
            throw std::runtime_error("Missing bundled shader: "+file);
          ++shaderReferences;
        }
      }
      check(shaderReferences > 0, "All 15 GLSL presets resolve their bundled files");
      {
        check(rt.TriggerCommand("title.options"), "Open native options");
        check(rt.ClickLogical(676.0f*1.6f,106.0f*1.6f), "Click STANDARD option");
        check(rt.ActiveResolution()==CrossDays::ResolutionGrid::Res800x600 &&
              rt.novelLogicalPresentation()==SDL_LOGICAL_PRESENTATION_STRETCH,
              "Standard chooses physical full-width presentation");
        engine.Iterate();
        auto &r = engine.GetRenderer();
        SDL_FRect fitted{};
        check(SDL_GetRenderLogicalPresentationRect(&r,&fitted) && fitted.x==0,
              "Standard physical viewport has no left pillarbox");
        SDL_Texture *previous=SDL_GetRenderTarget(&r);
        Kotonoha::TexturePtr target(SDL_CreateTexture(&r,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,1280,720));
        check(bool(target) && SDL_SetRenderTarget(&r,target.get()),"Create Standard pixel test target");
        SDL_SetRenderLogicalPresentation(&r,1280,720,SDL_LOGICAL_PRESENTATION_STRETCH);
        rt.render(r,1.0f);
        Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&r,nullptr));
        check(bool(px),"Standard native menu capture");
        const auto energy=[&](int x,int y) {
          Uint8 R,G,B,A; SDL_ReadSurfacePixel(px.get(),x,y,&R,&G,&B,&A);
          return int(R)+int(G)+int(B);
        };
        check(energy(5,200)>40 && energy(1274,200)>40 &&
              energy(640,20)<10 && energy(640,700)<10,
              "Standard menu covers both edges with only vertical letterbox");
        if (const char *out=std::getenv("CROSS_DAYS_DEBUG_CAPTURE")) {
          fs::create_directories(out);
          SDL_SaveBMP(px.get(),(fs::path(out)/"standard-options.bmp").string().c_str());
        }
        // Independently exercise the native scene/forced-subtitle viewport.
        struct SolidScene final : Kotonoha::Scene {
          using Scene::Scene;
          void render(Kotonoha::RendererRef r,float) override {
            SDL_SetRenderDrawColor(&r,255,255,255,255);
            SDL_FRect full{0,0,1280,720};
            SDL_RenderFillRect(&r,&full);
          }
        } solid(engine);
        SDL_SetRenderDrawColor(&r,0,0,0,255);
        SDL_RenderClear(&r);
        rt.renderScene(solid,r,1.0f);
        px.reset(SDL_RenderReadPixels(&r,nullptr));
        check(bool(px),"Standard scene presentation capture");
        check(energy(5,91)>700 && energy(1274,628)>700 &&
              energy(640,89)<10 && energy(640,630)<10,
              "Standard scene layer fills width and exactly rows 90..629");
        SDL_SetRenderTarget(&r,previous);
        const auto standard=CrossDays::CrossDaysUiLayout::ForGrid(rt.ActiveResolution());
        const auto full=standard.ProjectToLogical1280x720(676,179,1,1);
        const auto window=standard.ProjectToLogical1280x720(509,179,1,1);
        // Per proven retail contract (0x4079e0 / L-0176 / L-0185), native
        // Options FULL maps to desktop Borderless fullscreen (Alt+Enter is the
        // separate Exclusive fullscreen path covered by A6R9).
        check(rt.ClickLogical(full.x,full.y), "Native FULL option activates");
        check(engine.GetSettings().mode == Kotonoha::WindowMode::Borderless &&
              SDL_GetWindowFullscreenMode(&engine.GetWindow()) == nullptr,
              "Native FULL uses retail desktop Borderless fullscreen");
        engine.Iterate();
        check(rt.ClickLogical(window.x,window.y), "Native WINDOW option activates");
        check(engine.GetSettings().mode == Kotonoha::WindowMode::Windowed &&
              !(SDL_GetWindowFlags(&engine.GetWindow())&SDL_WINDOW_FULLSCREEN),
              "Native WINDOW restores Windowed mode");
        const auto wide=standard.ProjectToLogical1280x720(509,106,1,1);
        check(rt.ClickLogical(wide.x,wide.y), "Restore WIDE through Standard CMAP");
        check(rt.ActiveResolution()==CrossDays::ResolutionGrid::Res1280x720 &&
              rt.novelLogicalPresentation()==SDL_LOGICAL_PRESENTATION_LETTERBOX,
              "WIDE restores original presentation");
        check(rt.TriggerCommand("nav.close"),"Close native options");
      }

      {
        const auto standard = CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res800x600);
        const auto r = standard.ProjectToLogical1280x720(0,0,800,450);
        int gx=-1,gy=-1;
        check(r.x == 0 && r.y == 90 && r.w == 1280 && r.h == 540,
              "Standard fills width and preserves 75% height");
        check(standard.Logical1280x720ToGridPixel(1278,360,&gx,&gy) &&
              gx == 798 && gy == 300, "Standard full-width inverse CMAP mapping");
        check(rt.preferExclusiveFullscreen(), "Native fullscreen hotkey policy is exclusive");
      }
      const auto initialNodes = engine.debugNodes();
      check(initialNodes.size() > 1000, "Real KTRF playable node inventory");
      std::cout << "Playable node count: " << initialNodes.size() << std::endl;
      key(SDLK_F6);
      check(engine.GetDebug().isVisible(), "F6 opens independent Node Jump inspector");
      engine.Iterate();
      key(SDLK_F6);
      check(!engine.GetDebug().isVisible(), "F6 closes independent inspector");
      engine.debugJumpToNode(initialNodes.front().id);
      check(rt.GetState() == Kotonoha::GameState::Gameplay &&
            rt.debugNodeSelectionId() == initialNodes.front().id,
            "Direct title-to-node jump with exact KTRF identity");
      check(rt.GetState() == Kotonoha::GameState::Gameplay, "Native gameplay reports engine state");
      key(SDLK_F10);
      check(engine.GetDebug().isVisible(), "F10 opens native Debug Applets");
      engine.Iterate();
      {
        const auto hud = engine.GetDebug().hudText(1280.0f);
        check(hud.first.find("FPS:") != std::string::npos &&
              hud.second.find(rt.debugNodeSelectionId() + " | ") != std::string::npos,
              "HUD exposes FPS and exact node index + scene");
        // Render the real HUD and ImGui windows and inspect framebuffer pixels,
        // not just the visibility flag. Capture only into a disposable QA path.
        auto &renderer = engine.GetRenderer();
        int windowW=0, windowH=0;
        SDL_GetWindowSize(&engine.GetWindow(), &windowW, &windowH);
        SDL_SetRenderViewport(&renderer,nullptr);
        SDL_SetRenderClipRect(&renderer,nullptr);
        SDL_SetRenderScale(&renderer,1,1);
        SDL_SetRenderLogicalPresentation(&renderer,windowW,windowH,SDL_LOGICAL_PRESENTATION_STRETCH);
        SDL_SetRenderDrawColor(&renderer, 0, 0, 0, 255);
        SDL_RenderClear(&renderer);
        engine.GetDebug().setVisible(false);
        engine.GetDebug().renderMenu(renderer);
        Kotonoha::SurfacePtr hudPixels(SDL_RenderReadPixels(&renderer, nullptr));
        check(bool(hudPixels), "Rendered HUD framebuffer available");
        int cyan=0, gold=0;
        for(int y=0;y<hudPixels->h;++y)
          for(int x=0;x<hudPixels->w;++x) {
            Uint8 r,g,b,a;
            SDL_ReadSurfacePixel(hudPixels.get(),x,y,&r,&g,&b,&a);
            if(b>120 && g>r+30 && b>r+50) ++cyan;
            if(r>150 && g>100 && b<r-60) ++gold;
          }
        std::cout << "HUD pixels " << hudPixels->w << "x" << hudPixels->h << " cyan=" << cyan << " gold=" << gold << std::endl;
        if (const char *out=std::getenv("CROSS_DAYS_DEBUG_CAPTURE")) {
          fs::create_directories(out);
          SDL_SaveBMP(hudPixels.get(),(fs::path(out)/"hud.bmp").string().c_str());
        }
        check(cyan>20 && gold>20, "FPS and node clock visibly rendered in framebuffer");
        engine.GetDebug().setVisible(true);
        engine.GetDebug().renderMenu(renderer);
        Kotonoha::SurfacePtr panelPixels(SDL_RenderReadPixels(&renderer, nullptr));
        check(bool(panelPixels), "Real F10 applet framebuffer available");
        if(const char *out=std::getenv("CROSS_DAYS_DEBUG_CAPTURE"))
          SDL_SaveBMP(panelPixels.get(),(fs::path(out)/"hub.bmp").string().c_str());
      }
      check(engine.isStoryPaused() && rt.ScenePlayer().HasPauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::EngineDebug), "Debug pause reaches ORS player");
      const double before = rt.ScenePlayer().PositionSeconds();
      engine.Iterate();
      check(std::abs(rt.ScenePlayer().PositionSeconds() - before) < 1e-8, "Debug pause freezes native time");
      const bool fps = engine.GetDebug().getSettings().showFPS;
      key(SDLK_F9);
      check(engine.GetDebug().getSettings().showFPS != fps, "F9 FPS toggle");
      const bool clock = engine.GetDebug().getSettings().showNodeClock;
      key(SDLK_F8);
      check(engine.GetDebug().getSettings().showNodeClock != clock, "F8 clock toggle");
      key(SDLK_F6);
      engine.Iterate();
      engine.GetDebug().renderMenu(engine.GetRenderer());
      if (const char *out=std::getenv("CROSS_DAYS_DEBUG_CAPTURE")) {
        Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&engine.GetRenderer(),nullptr));
        check(bool(px), "Real F6 inspector framebuffer");
        SDL_SaveBMP(px.get(),(fs::path(out)/"inspector.bmp").string().c_str());
      }
      key(SDLK_F6);
      engine.GetDebug().openOptions();
      engine.Iterate();
      engine.GetDebug().setVisible(false);
      key(SDLK_F7);
      check(engine.GetDebug().isVisible(), "F7 translation applet opens");
      engine.Iterate();
      engine.debugRestartScene();
      check(rt.ScenePlayer().PositionSeconds() < 0.1, "Restart resets ORS clock");
      engine.debugAdvanceScene(0.25);
      check(rt.ScenePlayer().PositionSeconds() > 0.1, "Timed step advances real scene");
      check(engine.isStoryPaused() &&
            rt.ScenePlayer().HasPauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::EngineDebug),
            "Timed step restores debug pause");
      check(std::abs(engine.activeNodeSeconds()-rt.ScenePlayer().PositionSeconds())<1e-7 &&
            std::abs(engine.activeEventSeconds()-rt.ScenePlayer().PositionSeconds())<1e-7,
            "Engine node/event clocks follow native ORS time");
      {
        auto &player=rt.ScenePlayer();
        const auto manual=CrossDays::CrossDaysScenePlayer::PauseReason::Manual;
        player.AcquirePauseHold(manual);
        const double at=player.PositionSeconds();
        bool blocked=false;
        try { engine.debugAdvanceScene(0.1); } catch (const std::logic_error &) { blocked=true; }
        check(blocked && player.HasPauseHold(manual) &&
              std::abs(player.PositionSeconds()-at)<1e-8,
              "Timed step cannot bypass independent native manual hold");
        player.ReleasePauseHold(manual);
      }
      const auto nodes = engine.debugNodes();
      engine.debugJumpToNode(nodes.front().id);
      check(rt.ScenePlayer().IsLoaded() && rt.debugNodeSelectionId() == nodes.front().id,
            "Debug jump loads authored ORS with exact node index");
      const auto unchangedNode=rt.debugNodeSelectionId();
      const auto unchangedGeneration=rt.ScenePlayer().SceneLoadGeneration();
      bool invalidJump=false;
      try { engine.debugJumpToNode("4294967295"); } catch (const std::exception &) { invalidJump=true; }
      check(invalidJump && rt.debugNodeSelectionId()==unchangedNode &&
            rt.ScenePlayer().SceneLoadGeneration()==unchangedGeneration,
            "Invalid node jump preserves exact scene and generation");
      const auto route = root / "dump.ktnroute";
      engine.dumpKtrf(route.string());
      check(fs::file_size(route) > 0, "KTRF dump");
      const auto dumped=fileBytes(route);
      check(dumped==fileBytes(cfg.ktrfPath), "KTRF dump matches loaded retail graph bytes");
      bool overwrite=false;
      try { engine.dumpKtrf(route.string()); } catch (const std::exception &) { overwrite=true; }
      check(overwrite && fileBytes(route)==dumped, "KTRF dump refuses existing destination");
      engine.loadKtrf(route.string());
      check(rt.ScenePlayer().IsLoaded(), "KTRF load");
      const auto invalid = root / "invalid.ktnroute";
      std::ofstream(invalid) << "invalid";
      const auto graphBefore=rt.Session().Document();
      const auto nodeBefore=rt.debugNodeSelectionId();
      const auto generationBefore=rt.ScenePlayer().SceneLoadGeneration();
      const auto timeBefore=rt.ScenePlayer().PositionSeconds();
      bool rejected = false;
      try { engine.loadKtrf(invalid.string()); } catch (...) { rejected = true; }
      check(rejected && rt.ScenePlayer().IsLoaded() &&
            rt.Session().Document()==graphBefore &&
            rt.debugNodeSelectionId()==nodeBefore &&
            rt.ScenePlayer().SceneLoadGeneration()==generationBefore &&
            rt.ScenePlayer().PositionSeconds()==timeBefore,
            "Invalid KTRF rejected with graph, node, generation and time preserved");
      check(!rt.translationRoutes().empty(), "Translation routes enumerate real scripts");
      {
        // Query through the same cached selected-node path as drawRuntimeNodes.
        // Verify a real inactive ORS voice and prove no scene activation.
        const auto listed=engine.debugNodes();
        const auto activePath=CrossDays::CrossDaysLocalization::NormalizeScriptKey(
            rt.ScenePlayer().NarrativeState().scriptLogicalPath);
        const auto activeId=rt.debugNodeSelectionId();
        const auto generation=rt.ScenePlayer().SceneLoadGeneration();
        const auto position=rt.ScenePlayer().PositionSeconds();
        bool inspected=false;
        for (const auto &n:listed) {
          if (n.id==activeId || n.assets.empty() ||
              CrossDays::CrossDaysLocalization::NormalizeScriptKey(n.assets.front())==activePath)
            continue;
          const auto bytes=engine.GetAssets().read(n.assets.front());
          CrossDays::OrsScript script;
          CrossDays::OrsParseError error;
          if (!CrossDays::CrossDaysOrsParser::ParseCp932Bytes(bytes.data(),bytes.size(),&script,&error))
            continue;
          std::string voice;
          for (const auto &event:script.events) {
            if (event.kind==CrossDays::OrsCommandKind::PlayVoice)
              voice=rt.ScenePlayer().ResolveMediaAssetId(event.resourcePath,{".OGG",".ogg",".WAV",".wav"});
            if (!voice.empty()) break;
          }
          if (voice.empty()) continue;
          check(n.assets.size()==1,"Node inventory stays lightweight");
          const auto found=engine.GetDebug().selectedNodeAssets(n);
          check(std::find(found.begin(),found.end(),voice)!=found.end() &&
                engine.GetAssets().contains(voice),
                "Inactive selected-node inspector resolves real retail voice");
          check(engine.GetDebug().selectedNodeAssets(n)==found &&
                rt.debugNodeSelectionId()==activeId &&
                rt.ScenePlayer().SceneLoadGeneration()==generation &&
                rt.ScenePlayer().PositionSeconds()==position &&
                rt.ScenePlayer().HasPauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::EngineDebug),
                "Inactive node inspection leaves current scene and pause untouched");
          engine.debugJumpToNode(n.id);
          const auto voices=rt.debugSceneAudio();
          check(std::any_of(voices.begin(),voices.end(),[&](const auto &v){return v.id==voice;}),
                "Inactive inspector reference agrees with real loaded ORS");
          inspected=true;
          break;
        }
        check(inspected,"Inactive-node asset fixture found");
      }
      {
        // Choose two distinct canonical retail scripts with actual dialogue.
        // Seed colliding contextual keys at A's original section and B's
        // provisional section. The custom graph moves B onto physical A.
        const auto listed=engine.debugNodes();
        struct Fixture { std::string id,path; int section=-1;
                         CrossDays::LocalizationSourceItem cue; };
        std::vector<Fixture> fixtures;
        for (const auto &n:listed) {
          if (n.assets.empty()) continue;
          const auto section=rt.Localization().ResolveEffectiveNodeId(n.assets.front());
          if (std::to_string(section)!=n.id) continue;
          const auto bytes=engine.GetAssets().read(n.assets.front());
          CrossDays::OrsScript script;
          CrossDays::OrsParseError error;
          if (!CrossDays::CrossDaysOrsParser::ParseCp932Bytes(bytes.data(),bytes.size(),&script,&error))
            continue;
          const auto sources=CrossDays::CrossDaysLocalization::ExtractSources(script,section);
          const auto cue=std::find_if(sources.begin(),sources.end(),[&](const auto &s){
            if (s.slot!=CrossDays::LocalizationSlot::Text) return false;
            return std::any_of(script.events.begin(),script.events.end(),[&](const auto &ev){
              return ev.ordinal==s.eventOrdinal && ev.hasStartTick && ev.hasEndTick &&
                     ev.endTick>ev.startTick;
            });
          });
          if (cue==sources.end()) continue;
          fixtures.push_back({n.id,n.assets.front(),section,*cue});
          if (fixtures.size()==2) break;
        }
        check(fixtures.size()==2,"Two actual canonical dialogue scenes for KTRF remap");
        const auto &a=fixtures[0]; const auto &b=fixtures[1];
        const auto key=CrossDays::CrossDaysLocalization::ContextKey(b.cue.eventOrdinal,b.cue.slot);
        const auto provB=CrossDays::CrossDaysLocalization::DeriveDeterministicNodeId(b.path);
        auto &dict=engine.GetTranslation().mutableSections();
        const auto before=dict;
        dict[std::to_string(a.section)][key]="WRONG PHYSICAL NODE";
        dict[std::to_string(provB)][key]="B PROVISIONAL";
        dict[std::to_string(b.section)].erase(key);
        dict[std::to_string(b.section)].erase(b.cue.canonicalJapanese);
        const auto seeded=dict;
        const auto remapped=root/"remapped.ktnroute";
        const auto previousNode=std::find_if(listed.begin(),listed.end(),[&](const auto &n){return n.id==a.id;});
        check(previousNode!=listed.end(),"Original inspector node before remap");
        const auto previousAssets=engine.GetDebug().selectedNodeAssets(*previousNode);
        check(!previousAssets.empty() && previousAssets.front()==a.path,
              "Original inspector asset cache seeded");
        writeRemappedGraph(*rt.Session().Document(),static_cast<std::uint32_t>(a.section),
                            static_cast<std::uint32_t>(b.section),remapped);
        engine.loadKtrf(remapped.string());
        const auto remappedNodes=engine.debugNodes();
        const auto remappedNode=std::find_if(remappedNodes.begin(),remappedNodes.end(),[&](const auto &n){return n.id==a.id;});
        check(remappedNode!=remappedNodes.end(),"Remapped node still enumerable");
        const auto remappedAssets=engine.GetDebug().selectedNodeAssets(*remappedNode);
        check(!remappedAssets.empty() && remappedAssets.front()==b.path,
              "Successful graph replacement invalidates selected asset cache");
        engine.debugJumpToNode(a.id);
        check(rt.debugNodeSelectionId()==a.id && rt.translationRoute()==b.section &&
              CrossDays::CrossDaysLocalization::NormalizeScriptKey(
                  rt.ScenePlayer().NarrativeState().scriptLogicalPath)==
              CrossDays::CrossDaysLocalization::NormalizeScriptKey(b.path),
              "Custom graph reuses physical index without reassigning translation identity");
        const auto resolved=rt.Localization().Resolve(rt.translationRoute(),b.cue.eventOrdinal,
                                                      b.cue.slot,b.cue.canonicalJapanese);
        check(resolved.text=="B PROVISIONAL" && resolved.usedContextualKey && dict==seeded,
              "Remapped actual ORS uses its provisional section, never the old physical node");
        const auto provisionalCues=rt.ScenePlayer().Subtitles().sourceCueTexts();
        check(std::find(provisionalCues.begin(),provisionalCues.end(),"B PROVISIONAL")!=provisionalCues.end() &&
              std::find(provisionalCues.begin(),provisionalCues.end(),"WRONG PHYSICAL NODE")==provisionalCues.end(),
              "Loaded remapped subtitle cues use the correct provisional translation");
        engine.setTranslation(std::to_string(rt.translationRoute()),key,"B DEFINITIVE");
        check(rt.Localization().Resolve(rt.translationRoute(),b.cue.eventOrdinal,
                  b.cue.slot,b.cue.canonicalJapanese).text=="B DEFINITIVE" &&
              dict.at(std::to_string(a.section)).at(key)=="WRONG PHYSICAL NODE",
              "Live remapped translation edit preserves other script's original section");
        const auto definitiveCues=rt.ScenePlayer().Subtitles().sourceCueTexts();
        check(std::find(definitiveCues.begin(),definitiveCues.end(),"B DEFINITIVE")!=definitiveCues.end(),
              "Live edit refreshes remapped subtitle cues");
        dict=before;
        engine.loadKtrf(route.string());
        engine.debugJumpToNode(b.id);
        check(rt.translationRoute()==b.section && dict==before,
              "Restore original graph and dictionary without losing original identity");
      }
      bool translated = false, decodedVoice = false, eventStepped=false;
      std::string voiceId;
      const auto liveNodes = engine.debugNodes();
      for (size_t i = 0; i < liveNodes.size() && i < 25 &&
           (!translated || !decodedVoice || !eventStepped); ++i) {
        engine.debugJumpToNode(liveNodes[i].id);
        if (!eventStepped) {
          const auto at=rt.ScenePlayer().PositionSeconds();
          double expected=rt.ScenePlayer().DurationSeconds();
          if (!rt.ScenePlayer().NarrativeState().activeChoice.active) {
            for (const auto &ev:rt.ScenePlayer().Script().events) {
              using Kind=CrossDays::OrsCommandKind;
              switch (ev.kind) {
              case Kind::PrintText: case Kind::SetSELECT: case Kind::CreateBG:
              case Kind::PlayMovie: case Kind::PlayVoice: case Kind::PlayBgm:
              case Kind::PlaySe: case Kind::BlackFade: case Kind::WhiteFade:
              case Kind::Next: case Kind::Exit: case Kind::EndRoll:
                if (ev.hasStartTick) {
                  const double tick=CrossDays::CrossDaysOrsParser::TickToSeconds(ev.startTick);
                  if (tick>at+1e-7) expected=std::min(expected,tick);
                }
                break;
              default: break;
              }
            }
            if (expected>at+1.0/24.0 && expected<rt.ScenePlayer().DurationSeconds()-0.1 &&
                expected-at<5.0) {
              engine.debugAdvanceEvent();
              check(std::abs(rt.ScenePlayer().PositionSeconds()-expected)<1e-5,
                    "Next event stops on authored ORS boundary");
              eventStepped=true;
            }
          }
        }
        if (!decodedVoice) {
          const auto voices = rt.debugSceneAudio();
          if (!voices.empty()) {
            const auto clip = rt.debugOriginalAudio(voices.front().id);
            decodedVoice = clip && !clip->data.empty() && clip->spec.freq > 0;
            if (decodedVoice) {
              voiceId=voices.front().id;
              const auto listed=engine.debugNodes();
              const auto current=std::find_if(listed.begin(),listed.end(),[&](const auto &n) {
                return n.id==rt.debugNodeSelectionId();
              });
              check(current!=listed.end(),"Active node in inventory");
              const auto media=engine.GetDebug().selectedNodeAssets(*current);
              check(std::find(media.begin(),media.end(),voiceId)!=media.end(),
                    "Active inspector node includes actual ORS voice reference");
            }
          }
        }
        if (!translated) {
          const auto cues = rt.ScenePlayer().Subtitles().BoundCues();
          for (const auto &cue : cues) {
            const double at = cue.startSeconds + 0.05;
            if (at >= cue.endSeconds || at > 20.0 || cue.canonicalJapaneseText.empty()) continue;
            if (at > rt.ScenePlayer().PositionSeconds())
              engine.debugAdvanceScene(at - rt.ScenePlayer().PositionSeconds());
            const auto active = rt.activeTranslationKeys();
            const auto key = CrossDays::CrossDaysLocalization::ContextKey(cue.eventOrdinal, CrossDays::LocalizationSlot::Text);
            if (std::find(active.begin(), active.end(), key) == active.end()) continue;
            engine.setTranslation(std::to_string(rt.translationRoute()), key, "DEV integration test");
            translated = rt.dialogueText() == "DEV integration test";
            if (translated) {
              const auto visible=rt.ScenePlayer().Subtitles().currentCueTexts();
              check(std::find(visible.begin(),visible.end(),"DEV integration test")!=visible.end(),
                    "Live edit changes actual ASS cue source");
              check(engine.GetTranslation().text(rt.translationRoute(),key)=="DEV integration test",
                    "Engine and ORS editor use same dictionary");
              break;
            }
          }
        }
      }
      check(translated, "Live ORS translation updates active dialogue");
      check(decodedVoice, "Original voice decoded through dubbing hook");
      check(eventStepped, "Next dialogue/event exercised on actual retail script");
      const auto cwd = fs::current_path();
      fs::current_path(root);
      try {
        const auto ass = engine.GetForcedSubtitles().dumpForActiveNode();
        check(fs::exists(ass) && ass.extension() == ".ass", "Forced subtitle scaffolding exported");
        const auto originalAss=fileBytes(ass);
        bool duplicate=false;
        try { engine.GetForcedSubtitles().dumpForActiveNode(); } catch (const std::exception &) { duplicate=true; }
        check(duplicate && fileBytes(ass)==originalAss, "Forced subtitle generator refuses overwrite");
        engine.GetForcedSubtitles().reload();
        engine.GetForcedSubtitles().updateForActiveNode();
        check(engine.GetForcedSubtitles().activePath()==ass,
              "Generated ASS resolves through live forced subtitle renderer");
      } catch (...) { fs::current_path(cwd); throw; }
      fs::current_path(cwd);

      check(engine.ensureAssetOverlay() == root / "docs" / "overlay", "Writable overlay isolated");
      {
        auto &provider=engine.GetAssets();
        const auto png=provider.loadFrame("System/OPTION/OPTION.PNG",0);
        check(png && png->w>0 && png->h>0,"Asset inspector decodes retail PNG");
        const auto video=provider.loadFrame("System/SYSTEM/CROSSDAYSOP.WMV",0.25);
        check(video && video->w>0 && video->h>0,"Asset inspector decodes retail video frame");
        const auto original=rt.debugOriginalAudio(voiceId);
        check(original && !original->data.empty(),"Dubbing original available");
        const auto originalBytes=provider.read(voiceId,Kotonoha::AssetSource::Original);
        const auto overlay=engine.ensureAssetOverlay();
        writeOverlayVoice(overlay/provider.overlayWriteId(voiceId));
        provider.setOverlay(overlay);
        rt.debugOverlayAssetChanged(voiceId);
        const auto effective=provider.loadAudio(voiceId);
        const auto stillOriginal=rt.debugOriginalAudio(voiceId);
        check(provider.hasOverlay(voiceId) && effective.spec.freq==8000 &&
              effective.data!=original->data && stillOriginal &&
              stillOriginal->data==original->data,
              "Dubbing overlay affects effective audio while original PCM remains identical");
        check(provider.discardOverlay(voiceId),"Dubbing overlay removal");
        rt.debugOverlayAssetChanged(voiceId);
        check(!provider.hasOverlay(voiceId) && provider.read(voiceId)==originalBytes,
              "Discard restores original archive bytes");
      }
      Kotonoha::Log::clear();
      SDL_LogWarn(Kotonoha::LogCore,"Cross Days DEV applet regression marker");
      const auto logs=Kotonoha::Log::entries();
      check(std::any_of(logs.begin(),logs.end(),[](const auto &entry) {
        return entry.category==Kotonoha::LogCore &&
               entry.priority==SDL_LOG_PRIORITY_WARN &&
               entry.message.find("Cross Days DEV applet regression marker")!=std::string::npos;
      }),"System log captures actual SDL priority and message");
      auto settings = engine.GetSettings();
      settings.masterVolume = 0.43f;
      settings.masterMuted = true;
      engine.applySettings(settings, false);
      check(std::abs(engine.GetAudio().getMasterVolume() - 0.43f) < 0.01f && engine.GetAudio().isMasterMuted(), "Generic mixer settings");
      const auto oldUI = engine.GetUI().instanceId();
      settings = engine.GetSettings();
      settings.fontPath = "NotoSansJP-Regular.ttf";
      if (settings.fontPath == engine.GetSettings().fontPath)
        settings.fontPath = "";
      settings.debugUIScale = 1.25f;
      settings.vnTextColorOverride = true;
      settings.vnTextColor = {240, 220, 200, 255};
      engine.applySettings(settings, false);
      check(engine.GetUI().instanceId() != oldUI, "UI font changes replace actual UI");
      engine.Iterate();
      check(engine.GetSettings().debugUIScale == 1.25f, "Debug scale and font atlas update");

      engine.GetDebug().setVisible(false);
      engine.Iterate();
      check(!rt.ScenePlayer().HasPauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::EngineDebug), "Closing debug UI releases only engine hold");
      if (gpu) {
        auto &r=engine.GetRenderer();
        auto draft=engine.GetSettings();
        draft.upscaling.backend=Kotonoha::UpscaleBackend::MPV;
        draft.upscaling.preset=Kotonoha::UpscalePreset::Anime4KModeAFast;
        draft.upscaling.factor=2.0f;
        check(engine.GetUpscaler().supports(Kotonoha::UpscaleBackend::MPV),"OpenGL MPV backend available");
        Kotonoha::TexturePtr tex(SDL_CreateTexture(&r,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,64,64));
        check(bool(tex),"GPU fixture texture");
        std::vector<Uint32> pixels(64*64);
        for(int y=0;y<64;++y) for(int x=0;x<64;++x)
          pixels[y*64+x]=((x*4)<<24)|((y*4)<<16)|0x60ff;
        check(SDL_UpdateTexture(tex.get(),nullptr,pixels.data(),64*4),"Upload GPU fixture");
        const auto runShader=[&](const char *needle) {
          Kotonoha::Log::clear();
          engine.applySettings(draft,false);
          auto &out=engine.GetUpscaler().process(*tex,1);
          check(out.w==128 && out.h==128,"Actual GPU upscaled texture is 2x");
          const auto logs=Kotonoha::Log::entries();
          check(std::any_of(logs.begin(),logs.end(),[&](const auto &e){return e.message.find(needle)!=std::string::npos;}),
                "Real GLSL pipeline initialized, not linear fallback");
        };
        runShader("preset '");
        draft.upscaling.shaderFiles=Kotonoha::UpscaleShaderFileList({
          Kotonoha::FileResolver::engineAsset(fs::path("Anime4K")/"Anime4K_Upscale_Original_x2.glsl").string()});
        runShader("custom GLSL initialized");
        draft.upscaling.factor=1.0f;
        engine.applySettings(draft,false);
      }

    }
    fs::remove_all(root);
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << std::endl;
    fs::remove_all(root);
    return 1;
  }
}
