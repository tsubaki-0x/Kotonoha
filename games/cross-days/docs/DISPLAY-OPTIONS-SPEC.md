# Cross Days — Display Options specification

**Status:** implemented in the private worktree; targeted Release validation passed; physical-display QA remains pending. **Baseline:** `feature/cross-days-retail-english-overlay-20261123` @ `d5b13a6429fa4064c7214a8149b40d3c2a992ba8`.

## Implementation addendum — 2026-12-02 (authoritative over conflicting planning text below)

The owner-approved design in L-0181/L-0182 is now implemented in `games/cross-days/`. The older sections below are retained as research history only; where they conflict with this addendum, this addendum is the current contract.

- **Entry and transition:** the original Options CMAP ID19 remains the entry point. `InteractiveScreen::SomCon` is retained only as the compatibility/navigation slot, so the retail open/close animation, return destination and Ctrl+E/`bar.somcon` route are preserved. The visible page/header and Options entry use Display Options wording. No SomCon hardware controls are rendered; legacy `[MoveSom]` handling remains outside this page.
- **Cross Days artwork:** the page uses private derivatives of the retail SomCon frame/chip/popup artwork, not School Days artwork. External overlay files (`L-0186` polished): `DISPLAY.PNG` (800×450, open `OPTION.PNG`-style upper section + `SOMCON_SET`-style lower sub-panel + footer rule), `DISPLAY_CHIP.PNG` (752×276, transparent rounded corners, baked chevrons, exact `440×22` popup rows, `100×28` popup buttons, crimson-rose active factor tiles, and retail red `CLOSE` hover at `(649,1,102,34)`), `DISPLAY_POPUP.PNG` (800×450, intact logo/tagline + white dashed divider at `y=332`). The retail `SYSBASE.PNG` remains the background. No retail GPK is modified. The overlay lives at `games/cross-days/game-assets/display-options/System/OPTION/` and is staged beside the Windows executable by CMake.
- **CMAPs:** page maps `DISPLAY.CMAP` (800×600), `DISPLAY_WIDE.CMAP` (800×450), `DISPLAY_WIDE_NOTE.CMAP` (1024×576), `DISPLAY_WIDE_FULL.CMAP` (1280×720); popup maps have the same four grids. Page IDs are 1–17 (resolution, Resizable, VSync, Upscaler, Shader preset, seven factor choices, DEFAULT, APPLY, CLOSE); popup IDs are 1–7 rows, 8 Previous, 9 Next, 10 Close. ID19 is not reused in either new map. Tests verify all IDs in all eight maps.
- **Actual controls:** Resolution / Refresh rate; Resizable ON/OFF; VSync ON/OFF; Upscaler; 15 built-in shader presets; factors 1x, 1.5x, 2x, 2.5x, 3x, 3.5x, 4x; DEFAULT; APPLY; CLOSE. Capability filtering uses `Upscaler::supports/resolve`. There is no Custom GLSL, Browse, monitor selector, renderer row/switch, window-mode control or render-scale control. The existing Window/Full and STANDARD/WIDE controls remain on the main Options page.
- **Transaction semantics:** controls edit a draft. CLOSE discards unapplied changes. Non-geometry APPLY changes the live Engine settings and writes the isolated profile immediately; on save failure, live values are rolled back. Geometry-changing APPLY uses `Engine::applySettings(..., false)` as a preview and opens a 15-second Keep/Revert confirmation. Only Keep writes the profile; timeout, Revert or closing the confirmation restores the snapshot. A failed rollback leaves the modal retryable and disables Keep rather than claiming success. Exact display/mode availability is rechecked at commit; a vanished display or stale exclusive mode is rejected, never silently replaced.
- **Persistence:** the isolated `kotonoha-display-settings.json` profile is authoritative once loaded/committed. Legacy Config.DAT `FullScreen` is a first-run fallback only; it cannot overwrite an accepted profile on restart. The bundled overlay is stored as the named `cross-days-display-options` entry so EngineSettings serialization retains its path. The legacy Options Window/Full controls update the profile once it is authoritative. Alt+Enter is separate: it toggles exact Exclusive fullscreen (or Windowed), while legacy Config.DAT FullScreen remains the retail Borderless path.
- **Validation (`L-0186`, 2026-12-05):** full serial Release build of all targets in `build-a6r23-cross-days` exited `0` (no missing-`Fonts` post-build issue). Full Release CTest passed **41/41 (100%)** in `135.58 s`, including `A5UiFidelityTests`, `A5FullParityTests`, `A5LayeredAndUiAudioTests`, `M5EIntegratedE2ETests`, and `DebugAppletsTests`. Private playable package staged at `D:\Dev\_research\CrossDays-Laboratory-20261123\qa-build-display-options-a6r25\` with `Run-CrossDays-OpenGL-QA.bat` (enabling MPV + 15 shader presets on Windows) and `Run-CrossDays-D3D11-QA.bat`, verified with isolated headless and OpenGL smokes (`RC=0`). SDL dummy tests cannot enumerate a physical monitor, so actual resolution lists, a live exclusive-mode switch/Keep/Revert and monitor hotplug still require human QA on Windows.
- **Restrictions maintained:** no `lib/`, School Days, Android, dev/hybrid/PR #95, retail GPK, personal-save or retail-EXE changes; no commit, push or PR. The new artwork remains private and ignored by the `game-assets/*` ignore rule; it is not staged or a distributable commercial-asset package.

## 1. Scope and fixed decisions

- Add a DISPLAY entry to the existing retail Options page and an in-screen `OptionsSubpage::Display`; do not create a top-level screen or change `returnScreen_`.
- Preserve `OPTION.PNG`, `OPTION_CHIP.PNG`, all retail CMAPs and IDs 1–50. IDs 1–6 volume +/-; 7–18 general options; 19 SomCon reserved/compatibility only; 20 Close; 21–50 volume levels. Do not implement SomCon or reuse ID19.
- Renderer is informational/read-only in v1. No live renderer switch; no importing pending-restart code from other worktrees.
- New visual assets, if later authorized, stay in external `games/cross-days/game-assets/` overlay. Do not change retail GPKs or include commercial assets.
- Keep separate: legacy logical grid STANDARD/WIDE; physical monitor/window mode/resolution/Hz; internal renderer/renderScale/upscaler.

## 2. Retail screen and geometry evidence

Production flow: `CrossDaysGameRuntime::BuildCurrentScreenPlan` → `CrossDaysUiRenderPlans::BuildOptionPlan`, with `SYSBASE.PNG`, `OPTION.PNG`, `OPTION_CHIP.PNG` and per-grid CMAP (`CrossDaysGameRuntime.cpp:3670-3762`; `CrossDaysUiRenderPlans.cpp:902-1006`; `CrossDaysUiSurfaceResolver.cpp:181-215`). `LoadRetailCmaps` preloads `OPTION/OPTION` (`CrossDaysGameRuntime.cpp:197-215`). Do not extend the M3B `CrossDaysEnglishUiPrototype` (`CrossDaysM3BTests.cpp:73`; `CrossDaysScenePrototype.cpp:264`).

See [the complete raw 1-50 CMAP bounds inventory](DISPLAY-OPTIONS-CMAP-INVENTORY.md). It records all 50 exact bounds for all four maps. The 4:3 `OPTION.CMAP` was extracted read-only from retail `System.GPK`: 800x600 raster, 480,000 region bytes plus an 8-byte header. The three wide variants remain independently sourced from `a5b1-ui-specs.json`. Runtime selects the unsuffixed map for STANDARD 800x600.

Screenshot `a5-full-parity-visual-qa/02-options-idle.png` is 1280x720. Measured glyph bounds: OPTIONS x=23..157,y=33..55; CLOSE x=1173..1256,y=37..53; separator x=1114..1115; header strip borders y=15..16 and 73..74. WIDE_FULL ID20 Close hitbox is `(1117,18,163,54)`; extracted STANDARD ID20 hitbox is `(698,86,102,34)`. Proposed DISPLAY placement `(636,44)` applies only to the inspected 1280x720 screenshot and is not a 4:3 coordinate. Use a separate extension hit-test (internal ID51 or independent rectangle); never modify IDs 1-50 or overlap the active map ID20 rectangle. The 4:3 map geometry is known, but visual header/glyph placement remains unverified because no genuine 800x600 Options capture was found.

`CrossDaysUiLayout.hpp:13-46`: authored 800×450 canvas; 800×600 STANDARD scale 1/yOffset 75; 800×450 scale 1; 1024×576 scale 1.28; 1280×720 scale 1.6. Menus/CMAPs use full-width 800×600 mapping; native 16:9 scene picture is separately vertically fitted for STANDARD (`CrossDaysGameRuntime.cpp:43-64`). Resolver candidate order is selected suffix, WIDE_FULL, WIDE, unsuffixed (`CrossDaysUiSurfaceResolver.cpp:181-214`). Existing Options uses mouse/CMAP, ESC and right-click back; no directional focus or gamepad mapping is present (`CrossDaysGameRuntime.cpp:3408-3505,3527-3579`). Add deterministic focus, arrows/D-pad, Enter/A, Escape/B, mouse and hover for the new subpage. Existing retail hit dispatch is `CrossDaysGameRuntime.cpp:2630-2755`.

## 3. Proposed wireframe

Design-only coordinates in the 800×450 logical canvas (not retail hitboxes):

```text
┌──────────────────────────────────────────────────────────────────────┐
│ OPTIONS                         DISPLAY                    CLOSE      │
├──────────────────────────────────────────────────────────────────────┤
│ DISPLAY OPTIONS                                                     │
│  DISPLAY                                      RENDERING              │
│  Window mode       [ Windowed ▾ ]              Active renderer       │
│  Monitor           [ Display 1 ▾ ]             [ Direct3D 11 ]       │
│  Resolution        [ 1920 × 1080 ▾ ]            Renderer changes     │
│  Refresh rate      [ 60 Hz ▾ ]                 require restart      │
│  VSync             [ ON / OFF ]                                      │
│                                                Upscaler [ Auto ▾ ]   │
│                                                Factor [ 1.0× ── ]    │
│                                                Render scale [100%]   │
│                 [ APPLY ]   [ CANCEL ]   [ BACK ]                    │
└──────────────────────────────────────────────────────────────────────┘
```

Proposed content frame x=40..760,y=58..414; columns x=64..382 and 414..736; row pitch 38–42 logical px; footer y=390..426. Validate STANDARD top/bottom safe areas before freezing positions.

## 4. Controls and capability filtering

| Control | Values / rules |
|---|---|
| Window mode | Windowed, Borderless, Exclusive Fullscreen, only if current SDL/window backend supports it. |
| Monitor | Connected SDL displays, labels 1-based; internal index zero-based. Re-enumerate on page open and Apply. Reject vanished displays. Monitor change resets fullscreen tuple to that display's desktop mode. |
| Physical resolution | Use `DisplayModeCatalog::Enumerate(display)`. Windowed changes physical window width/height; Exclusive selects supported fullscreen dimensions/Hz; Borderless displays desktop dimensions read-only. Choosing a non-desktop mode in Borderless must explicitly change the draft to Exclusive and visibly say so. |
| Refresh | Rates tied to selected mode. Only selectable in Exclusive; Windowed/Borderless display current/desktop Hz informationally. Never invent modes. |
| VSync | ON/OFF through Engine; disable with reason if backend cannot query/apply. |
| Renderer | Active SDL renderer name + capability summary; read-only v1. |
| Upscaler | Show only `supports()`-true backends. With module enabled: None/Linear/Auto always; MPV only OpenGL + current GL context; MetalFX only Metal + compiled framework + successful device/texture probe. Feature-off: None/Linear/Auto only. |
| Factor | 1.0×–4.0×; 1.0 disables upscaling. |
| Render scale | Advanced 0.25–1.0; internal render target only, not physical resolution or STANDARD/WIDE. |

States: normal, hover/focused, pressed/active, disabled/unavailable (with reason), changed-in-draft, pending-confirmation. Labels via `CrossDaysUiCatalog`; EN complete, pt-BR/ES partial, JA fallback EN (`CrossDaysUiCatalog.cpp:7-72,81-90`).

## 5. Engine, Config.DAT and persistence contracts

`EngineSettings` fields/defaults: physical width/height 1280×720; display 0; desktop Windowed (mobile Borderless); fullscreen tuple 0/0; refresh 0; resizable/VSync true; renderScale 1; renderer empty; upscaler Auto/Anime4K/factor 1/no shader files (`Settings.hpp:10-46`). JSON v1 load keys and validation: `Settings.cpp:52-80,88-209`; save reconstructs a new known-fields object (`:238-320`), so unknown JSON fields are not automatically preserved. Add explicit merge/version policy for extensions.

`DisplayModeCatalog.cpp:17-20,25-68` filters invalid dimensions/Hz, dedupes width/height with refresh delta under 0.02 Hz, normalizes Windows 29/59/119 to NTSC fractions and sorts descending by area/width/height/Hz. Windows uses selected HMONITOR 32-bit DEVMODE (`:126-155`), SDL fullscreen modes + desktop fallback (`:158-172`). `Select` changes window size in Windowed; a non-desktop choice in Borderless promotes to Exclusive; stores fullscreen tuple/Hz (`:97-117`). Display indices can change after hotplug/reorder; do not treat them as stable hardware IDs.

`Engine::applyWindowSettings` applies display, fullscreen mode, geometry/resizable and VSync (`Engine.cpp:327-420`); it validates display availability, resolves closest supported Exclusive mode, exits/re-enters fullscreen around geometry changes, and calls SDL VSync get/set. `Engine::applySettings` validates and rejects renderer changes/unsupported upscaler before mutation (`:423-432`); applies window/VSync/upscaler/audio and optional save (`:440-461`); on exception restores prior settings and attempts native window/upscaler/audio rollback (`:462-476`). Native state may partially change before failure; rollback may also fail. No timed Keep/Revert exists.

`CrossDaysGameRuntime::init` loads Config.DAT and maps legacy `WindowWidth/WindowHeight` to logical `activeRes_` (`CrossDaysGameRuntime.cpp:315-331`); layout mapping is `CrossDaysUiLayout.hpp:13-46`. These are not physical `EngineSettings.width/height`.

**Legacy FullScreen mapping proven:** Engine loads settings JSON before `runtime.init` (`Engine.cpp:199-224,295-296`). If Config.DAT exists, runtime applies its `FullScreen` boolean (`CrossDaysGameRuntime.cpp:315-365`). Retail `0x4079e0.c:27-56` sets popup/visible style `0x90000000`, places the window at the selected monitor rectangle, and uses topmost `HWND_TOPMOST` when the flag is true; false restores decorated style `0x90ca0000` (`0x402450.c:21-28`). This is desktop/borderless fullscreen, not an exclusive display-mode switch. Port maps `FullScreen=1` to `WindowMode::Borderless` and `0` to `Windowed`; the legacy boolean cannot request Exclusive. A future explicit versioned display profile may select Exclusive independently, but it must have clear precedence over the legacy boolean.

`OptionsToConfigDat` builds the known retail key/value update map (`CrossDaysUiModels.cpp:151-182`). `SaveConfigDatAtomic` now loads the existing parsed Config.DAT map, overlays those updates, and atomically writes the merged result (`CrossDaysPersistence.cpp:947-980`); `LoadConfigDat` rejects directory/inspection/read/parse failures rather than treating them as an empty file (`:923-960`). Well-formed unique unknown key/value pairs therefore survive. Limitation: the codec canonicalizes the parsed map; comments, malformed/unrecognized raw lines, duplicate keys, and embedded quote/newline values are not losslessly retained (`CrossDaysPersistenceCodec.cpp:442-484`). Never invent retail keys for monitor/Hz/VSync/renderer/upscaler.

Cross Days sets `persistSettings=false` (`main.cpp:128-131`). Only DEV with explicit `--config` sets `configDir/kotonoha-dev-settings.json` (`main.cpp:200-205`); DIST has no Engine settings path, and empty `settingsPath` makes `Engine::saveSettings` a no-op (`Engine.cpp:497-500`). Config.DAT lives in the separate Cross Days config directory. The feature must provide an explicit versioned display profile path in BOTH DEV and DIST, separate from Config.DAT and Save; keep `--documents`/`--config` isolated in tests.

Renderer startup-only: Cross Days accepts `--renderer`/`--software` (`main.cpp:172-181`); Engine applies override and creates SDL renderer (`Engine.cpp:222-224,256-262`); live apply rejects renderer changes (`:423-427`). Upscaler support: None/Linear/Auto always; MPV needs OpenGL/current context; MetalFX needs exact Metal, compiled framework and device probe (`Upscaler.cpp:267-291`; `MPVCompatibleUpscaler.cpp:1113-1117`; `MetalFXUpscaler.mm:340-356,557-560`; `lib/CMakeLists.txt:391-403`). Auto→MetalFX on supported Metal, MPV on OpenGL, Linear otherwise. Feature-off supports None/Linear/Auto only (`Upscaler.cpp:628-660`). Factor 1 disables, range 1–4 (`:153-156,209-215`). Startup can replace unsupported saved backend with Auto (`Engine.cpp:265-271`); live apply rejects unsupported (`:428-432`).

## 6. APPLY / CANCEL / BACK

Keep four snapshots: live-at-open, editable draft, persisted profile and known-good rollback snapshot. Editing changes only draft; no OS setting changes until Apply.

- **APPLY:** validate display/mode/backend still available; apply supported live fields as one operation. For mode/display/resolution changes, show 10–15 s Keep/Revert. Keep atomically persists profile. Revert/timeout restores previous live snapshot and does not persist. On apply failure show error and attempt rollback; never claim success if rollback fails. VSync/renderScale/upscaler can share transaction. Renderer stays unchanged.
- **CANCEL:** discard draft and return to Options; no live rollback needed because nothing was applied. Do not persist.
- **BACK/ESC/right-click/B:** if draft dirty, prompt Discard changes? Yes discards; No stays. If clean, return directly. Options Close keeps original Title/Playing destination.
- **Rollback failure/hot-unplug:** report exact error; use safe desktop/current mode only if Engine can establish it; never persist failed target.

Generic `SettingsMenu` is reference only: it drafts settings (`SettingsMenu.cpp:53-73`), but audio/VN speed are live and close persists audio (`:75-115,212-216`). Cross Days does not call `Engine::openSettings`; do not reuse its generic UI.

## 7. Navigation and localization

Flow: Options (Title/Playing) → DISPLAY → Display subpage → Apply/confirmation or Cancel/Back → Options → original Close → Title/Playing. Never mutate `returnScreen_`. Focus order: Window mode, Monitor, Resolution, Refresh, VSync, Renderer info (skip if read-only), Upscaler, Factor, Render scale, Apply, Cancel, Back. Support mouse/hover, arrows/D-pad, Enter/A, Escape/B. Disabled rows remain visible with a reason but are skipped by focus. Add EN/pt-BR/ES and JA fallback labels and localized errors; never cover retail text, sprites, credits or safe zones.

## 8. Future implementation stages (separate approval required)

1. Versioned profile path for both DEV/DIST; Config.DAT unknown-key merge; Borderless precedence fix + tests.
2. Engine adapter for capabilities, display enumeration, validation, safe apply/rollback and Keep/Revert; no renderer switch.
3. Options subpage state and additive header hit-test; preserve IDs/assets; keyboard/controller focus and localization.
4. Retail-style drawing and visual states using external overlay assets only.
5. Hotplug, unsupported modes/upscalers, rollback and DEV/DIST regression hardening.
6. Renderer selection only after a separate safe restart transaction: candidate persistence, startup verification, timeout/fallback to known-good and profile restoration on startup failure. Not v1.

## 9. Acceptance tests

- Four retail layout routes; exact existing IDs 1-50 bounds/actions preserved; ID19 untouched; separate Display hit-test; all four map bounds must match the extracted/inventoried tables; 4:3 visual-header parity still requires a genuine 800x600 capture.
- Navigation/return from Title and Playing; mouse, hover, arrows/D-pad, Enter/A, Escape/B; deterministic focus order.
- Retail image/hover parity; normal/hover/pressed/disabled/draft states; localized labels fit safe areas.
- Windowed/Borderless/Exclusive physical behavior; Borderless desktop mode; non-desktop selection explicitly promotes draft to Exclusive.
- Multiple monitors, unplug/reorder and mode removed between selection and Apply; no stale monitor index persisted as stable identity.
- VSync ON/OFF or disabled reason; renderScale 0.25/1; factor 1/4; incompatible upscaler filtered; Auto resolves correctly.
- Validation failure, native partial mutation, rollback failure, Keep, Revert and timeout; failed settings never persisted.
- Cancel/Back discard all draft; prompt only if dirty; no live leakage before Apply.
- Config.DAT `FullScreen=1` restores Borderless desktop fullscreen; `0` restores Windowed; well-formed unknown key/value pairs survive merge; malformed files fail closed; no fabricated display keys.
- DEV and DIST both load/save versioned profile from explicit isolated paths; `--documents`/`--config` tests isolated.
- Renderer remains read-only until safe restart transaction is separately reviewed.

## 10. Verification and open limitation

Read-only planning; no source edits, builds, tests, retail EXE/installer, Frida, save access, GPK modification, Android, School Days, branch changes, commit, push or PR. A6-R24 evidence already recorded: CTest 41/41, A6-R21 integration 87/87, OpenGL/D3D11 smoke exit 0, private package 71 files, GPK integrity 21/21. These are not human QA approval; human QA remains pending.

`OPTION.CMAP` extraction is complete and documented in the inventory, including source SHA-256 and raw dimensions. Remaining visual limitation: candidate Options captures inspected (`a4m3-visual-qa/ui_options_en.bmp`, `a4m5-visual-qa/m5e_05_options.bmp`) are both 1280x720; retail `OPTION.PNG` is 800x450. No genuine 800x600 Options capture is currently available, so 4:3 visual header/glyph placement and exact DISPLAY insertion position remain provisional. The 4:3 Close hitbox is exact: ID20 `(698,86,102,34)`.
