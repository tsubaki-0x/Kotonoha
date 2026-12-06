# Permanent Requirements — Cross Days × Kotonoha v3

**Português (Brasil):** [REQUIREMENTS.pt-BR.md](REQUIREMENTS.pt-BR.md)

This document consolidates the **permanent architectural, functional, and forensic requirements** set by the project owner for developing the **Cross Days** port in the **Kotonoha v3** engine.

> **Mandatory handoff and compaction preservation rule:** every agent, contributor, or session working under `games/cross-days/` **must read this document and the universal journal** ([LABORATORY.pt-BR.md](LABORATORY.pt-BR.md) / [LABORATORY.md](LABORATORY.md)) before starting any new task. Requirements `REQ-001`, `REQ-002`, `REQ-003`, `REQ-004`, `REQ-005`, and `REQ-006` **must never be dropped, weakened, or silently altered** across context compactions, agent switches, handoffs, or later stages.

---

## Executive summary

| ID | Title | Current status | Primary stage |
|---|---|---|---|
| **REQ-001** | Exact layered English UI (`Layer 1` 21 retail GPKs + `Layer 2` exact `Packs - english` resources, **with owner-authorized exception restoring the original retail intro and Layer 1 `MENUBAR*.CMAP`/`BACKLOG`**) (`L-0064`, updated in `L-0091`..`L-0095`) | **PARTIAL FOR DISTRIBUTION / IMPLEMENTED IN EXACT LAYERS** (`28` exact `Ex01.gpk` PNG/Telop surfaces + Layer 1 retail `LOGO.PNG`/`LOGO.WMV`/`STARTSCRIPT.INI`/`CROSSDAYSOP.WMV` + `3` retail 14-ID `MENUBAR*.CMAP`s & authentic `BACKLOG` sprite; zero manual `SDL_ttf` translations; patch PNG credits preserved; remains partially complete for distribution while `Ex01.gpk` is an external dependency) | A5/A6 (`L-0091`..`L-0096`) |
| **REQ-002** | Preservation, provenance, and dual baseline for `GlobalFlag.DAT` (apparently 100%) | **PRESERVED, HARDENED & DUAL-BASELINE VALIDATED** (original & forensic copy untouched; Windows atomic persistence validated in A4-M5 and A5; full `Save*.DAT`/thumbnail interoperability in A6-R5) | A3.1, A4-M4/M5, A5, and A6-R5 |
| **REQ-003** | KTRF infrastructure audit, compatibility, and reuse (`cross-days.ktnroute`) | **EXHAUSTIVELY VALIDATED + `23/23` CLEAN ENDINGS IN C++ VM** (`lib/` and `school-days-hq.ktnroute` untouched; private `cross-days.ktnroute` `625,076 B`/`16` sections with `CDBK`/`CDSP` validated across `31` routes, `1,993` Next, `1,985` Back, and **100% of `23/23` clean `(0,0)` New-Game endings replayed live in C++ KTRF VM via `0x415eb0 -> 0x41bbe0` fix**) | A4-M4/M5, A6-R4, and A6-R7 |
| **REQ-004** | Custom ASS/`libass` subtitles and narrative localization independent of `FONTDATA.DAT` | **INTEGRATED IN RUNTIME (AUTHORIZED VISUAL EXCEPTION — DOES NOT AUTHORIZE INVENTED CHOICE UI)** (`SubtitleScene` + `libass` + Cross Days `styles.ass` integrated; narrative translation swaps text only while preserving the original choice system) | A4-M2..M5, A5, and A6 |
| **REQ-005** | Visual, interactive, behavioral, audio parity and **full reproduction of Skip/speeds, 3-stage `START -> Gameplay` & `Skip`/`Back`/`SuperSkip` fades, `X`/`Alt+F4`/`Ctrl+Q` ExitConfirm, `InputIdleCursorManager`, Replay RMB/ESC exit, `SomCon` Pause/Resume/Seek software FSM, strict `SaveVersion 1.0f`/identifiable-`0.0f` gate, `BaseSheet` menu/popup animations, original choices, MenuBar musical notes, scene continuity & ABC mouth system** (`L-0085`, extended in `L-0091`..`L-0114`) | **IMPLEMENTED THROUGH A6-R11 (`A6-R7` HUMAN-APPROVED IN TESTED SCOPE; `A6-R8`/`A6-R9`/`A6-R10`/`A6-R11` AUTOMATED & AWAITING OWNER GPU+AUDIO QA)** (real-GPU, Windows OS DPI & audible human QA mandatory on `qa-experimental-a6-r11` & `qa-runtime-a6-r7-abc`) | A5 & A6-R1..R11 (`L-0091`..`L-0114`) |
| **REQ-006** | Systematic Reverse Engineering, traceability, and independent validation (`L-0093`..`L-0114`) | **UNDERWAY INCREMENTALLY (`A6-R0`..`A6-R11` COMPLETED; `schema 11.0.0`)** (`4,640` comparable / `4,644` expanded / `4,868` raw -> `4,867` true audited removing `1` UTF-16LE artifact `0x45005b`, `EVIDENCE_INDEX.json` `schema 6.0.0` `125` files, `vtables-audit.json` `118` vtables, `22` classes, `127` fields, `33` subsystems 10-criteria gate [`12 CLOSED_VERIFIED`, `8 CLOSED_WITH_JUSTIFIED_EXCEPTIONS`, `11 OPEN_GAPS`, `2 SPECIFIED`], `100%` `U2+` on `4,640` & `4,867` / `0` mass promotions, Route 30 `385K` vs `380K` proven, `ORSExecutor+0x218` aliasing proven, `11` standalone C++17 models + `RetailLayouts.hpp` PASS, `28/28` CTests incl. real differential suite) | A6 (`L-0093`+) |

---

## REQ-001 — Integrated native English UI (`L-0064`)

### 1. Origin
- Definitive owner requirement recorded in `L-0064` (`2026-11-24`), reaffirmed in A1, A2, A3, and permanently consolidated in A3.1 (`L-0071`/`L-0072`).

### 2. Description and scope
- **Definitive layered directive (`L-0091`/`L-0092`):** manual `SDL_ttf` UI translation, redrawing labels, and covering image text with solid color rectangles have been **expressly rejected**. `REQ-001` requires a **two-layer asset resolution architecture** built over the real game and owner-provided English patch resources:
  - **Layer 1 (Untouched Retail Base):** the **21 original retail GPKs** (`D:\Cross Days - Retail Limpo\Packs`), mounted strictly read-only and never modified.
  - **Layer 2 (Exact English Patch Overlay):** the **exact unmodified resources** inside `Ex01.gpk` (plus real documented path redirections from `SysENGMenu.dll` / `CrossDaysENG.exe` / `Ini.gpk`), resolved deterministically with `Layer 2 -> Layer 1` precedence through Kotonoha's `AssetProvider` when the read-only patch directory (`--english-patch`) is mounted and `--ui-lang en` is active — without running `CrossDaysENG.exe`, loading `SysENGMenu.dll`, or modifying `Ini.GPK` or any of the 21 retail GPKs.
- **Full preservation of patch art and credits + Owner-authorized original retail intro exception (`L-0093`):** DO NOT translate, DO NOT redraw, DO NOT cover text with rectangles, DO NOT alter colors, DO NOT strip attributions/credits that already exist inside the patch's real PNGs (such as `System Mod 1.0` / `Juan Ochoa 2018` in `OPTION.PNG`), and DO NOT add new signatures or credits. **Owner-authorized exception (`L-0093`):** remove **exclusively** the intro overrides (`SYSTEM/SYSTEM/LOGO.PNG` & `SYSTEM/SYSTEM/LOGO.WMV` -> `Ex01/GENERAL/LOGO.*`) from Layer 2, restoring the original retail intro (`System/System/Logo.wmv`, `System/System/Logo.png`, `STARTSCRIPT.INI`, and `System/System/CROSSDAYSOP.WMV`) from the 21 untouched retail GPKs while leaving all other approved English Layer 2 surfaces untouched. Furthermore, `MENUBAR*.CMAP` hitmaps use the intact 14-ID retail hitmaps (`1..14`, fixing the patch's missing ID 12 and `MenuNar_Wide_Full.cmap` typo) and the ID 12 `BACKLOG` slot uses the authentic retail Layer 1 English sprite (`System.GPK:MENUBAR/MENUBAR_CHIP.PNG`, `(201, 229, 98, 19)`), with zero invented `SDL_ttf` captions.
- **Strict separation between technical implementation and public redistribution rights:** the layered code resolves the owner's local read-only `Ex01.gpk` at runtime; **no commercial retail or patch assets are committed to Git/GitHub or included in public releases** without explicit legal review and authorization.
- Areas untouched by the patch (`BackLog`, `Option/SomCon`, `TitleBase`, `Replay_Thm01..04`, `End_*`, `SysBase`, empty `Save/Load` slots) resolve 100% from Layer 1 retail with zero inventions.
- The Japanese narrative remains preserved; this requirement **does not** require a full narrative translation (`REQ-004` remains independent).

### 3. Objective acceptance criteria
1. In English mode (`--ui-lang en` with `--english-patch` pointing to the read-only patch directory), every redirected Layer 2 resource (`33` resources mapped in the deterministic manifest) loads byte-for-byte with SHA-256 and pixel equality **100% identical** to the original `Ex01.gpk` entry before resolution scaling, with zero manual `SDL_ttf` UI translations and zero cover rectangles over static UI.
2. In Japanese mode (`--ui-lang ja`) or without Layer 2 mounted, the port runs 100% on Layer 1 (the 21 untouched retail GPKs).
3. Neither the 21 retail GPKs nor the 4 files in `Packs - english` are modified on disk, and zero proprietary or patch binaries/assets are committed to Git.
4. The only technical path-mapping fix over `SysENGMenu.dll` is correcting its `MenuNar_Wide_Full.cmap` typo directly to the real `Ex01/ENG/MENU/MENUBAR_WIDE_FULL.CMAP` entry already inside `Ex01.gpk` (without modifying the archive).
5. The Japanese narrative in the 21 retail Packs remains accessible and unaltered.

### 4. Safety and integrity constraints
- Use **only original or properly licensed resources**; never embed proprietary third-party or patch binaries, images, fonts, or assets without permission.
- External overlays (`--asset-overlay`) may be used for research experiments only, never as a final distribution dependency.
- Never modify `Ini.GPK`, `Script.GPK`, or any of the 21 original retail GPKs.
- Never equate `.cmap` geometry alone with complete visual fidelity (validate real GPU rendering separately).

### 5. Dependencies
- Read-only Cross Days GPK provider isolated in `games/cross-days/` (A4 Milestone 1) with safety bounds aligned to the Python oracle (`16 MiB` compressed index / `32 MiB` decoded index).
- Retail `FONTDATA.DAT` decoder (`22,421` glyphs) + original/licensed English UI rendering.
- Shared Windows + Android architecture (single game-logic codebase).

### 6. Current status
- **SPECIFIED** (A1–A3 static analysis complete: 20 DLL path substitutions + 5 EXE keys + 11 UI areas + 72 `.cmap` files + `FONTDATA.DAT` mapped; **0 production C++ implemented**).

### 7. Responsible implementation stage
- **A4 Milestone 3** (mocked-data menu prototype with original assets), **A4 Milestone 4** (functional native English UI wired to real contracts), and **A4 Milestone 5+** (progressive integration with validated audio/script/persistence/routing subsystems).

### 8. Required completion evidence
- Synthetic and differential tests for native UI resolution (allowlist, safe fallback, zero dependency on the four patch files).
- Verified run against the 21 untouched retail GPKs in an isolated directory (post-run hash check = 100% intact).
- Real-GPU visual verification (Windows) and later physical Android hardware QA, clearly separating static validation, CTest, mocked prototype, and functional menu verification.

---

## REQ-002 — Preservation, provenance, and dual baseline for `GlobalFlag.DAT` (apparently 100%)

### 1. Origin
- Reported by the owner during A3 review (`2026-11-24`): Cross Days' `GlobalFlag.DAT` at `D:\Cross Days - Retail Limpo\Save\GlobalFlag.DAT` was manually replaced with an apparently 100% progress version during A3 research. Formalized as a permanent requirement in A3.1 (`L-0071`/`L-0072`).

### 2. Description and scope
- The `GlobalFlag.DAT` currently present in the clean retail folder **must not** be treated as belonging to a virgin installation and **must not** be assumed to be proven 100% complete prior to empirical validation against `RouteProc.dll` and `SystemMenu.dll`.
- An isolated, labeled private copy of the current `GlobalFlag.DAT` is preserved in the research laboratory outside Git without modifying or overwriting the owner's personal file.
- The absence of a proven virgin `GlobalFlag.DAT` baseline is explicitly recorded (`RETAIL-MANIFEST.json` does not include `GlobalFlag.DAT`, since it is generated at runtime).
- Future tests covering unlocks, `RouteMap`, `Replay`, endings, `AllClear`, and persistence must execute against **two independent isolated baselines**:
  1. **Baseline A (Synthetic/Clean Virgin State):** empty or controlled synthetic `GlobalFlag.DAT` inside disposable `--documents`/`--config` directories.
  2. **Baseline B (Isolated Owner Apparent-100% Copy):** disposable working copy derived from the preserved reference `forensic-refs/globalflag-owner-apparent-100pct/GlobalFlag.DAT`, used exclusively in temporary isolated directories.

### 3. Objective acceptance criteria
1. Exact location, byte size (`50,560 B`), timestamp, and SHA-256 (`59C9D9EDA90E8F553B50D9E9F09E2B542BA6264C2F01DF70D36B86A44F57EC75`) recorded locally and in a private provenance manifest (`GLOBALFLAG-PROVENANCE.json`).
2. Isolated private copy preserved at `D:\Dev\_research\CrossDays-Laboratory-20261123\forensic-refs\globalflag-owner-apparent-100pct\GlobalFlag.DAT` with SHA-256 = **100% MATCH** and the owner's original file untouched.
3. Absence of a proven virgin baseline explicitly documented (never mistaking external unverified `D:\Cross Days\crossdays_guda\Save\GlobalFlag.DAT` for a virgin baseline).
4. Reproducible investigation plan for future validation of binary `FlgH` encoding, scene keys (`1,681` present in file vs `1,679` from `_GetScriptMax@0` vs `2,031` `.ORS` entries in `Script.GPK`), `SP*` checkpoints (`77`), Replay unlock flags (`REPN_*`), `AllClear`/`EndClear`/`EndNo`, and safe read/write compatibility in disposable directories.

### 4. Safety and integrity constraints
- **Never** alter, overwrite, migrate, or delete the owner's personal `GlobalFlag.DAT` or `Config.DAT`, or School Days HQ personal saves.
- **Never** commit `GlobalFlag.DAT`, full personal key/value dumps, or private saves to Git, public reports, or external services.
- **Never** claim the current `GlobalFlag.DAT` is proven 100% complete before empirical validation of the full flag/ending/scene table in stage R6.
- All future tests must isolate state via disposable `--documents` and `--config` directories.

### 5. Dependencies
- Full static reverse engineering of persistence (`FlgH`, `SLog`, `Config.DAT`) and unlock rules in `SystemMenu.dll` / `CrossDays.exe` / `RouteProc.dll` (stages **R5** and **R6**).
- Exact reconciliation of `_GetScriptMax@0 = 1,679`, `2,031` `.ORS` entries in `Script.GPK`, and `1,681` scene keys observed in the preserved `GlobalFlag.DAT`.

### 6. Current status
- **PRESERVED & AUDITED (safe metadata in A3.1):** isolated private copy SHA-256 verified; binary `FlgH` structure confirmed readable (`50,560/50,560 B`, `1,808` entries); **semantic 100%-completeness validation and runtime read/write testing not yet performed**.

### 7. Responsible implementation stage
- **A3.1** (preservation and private manifest — completed), **R5/R6** (static RE of unlock, Replay, RouteMap, and persistence rules), and **future A4+ persistence/QA milestones** (synthetic tests and isolated dual-baseline validation).

### 8. Required completion evidence
- Private `GLOBALFLAG-PROVENANCE.json` with SHA-256 verified before and after any test run.
- Automated C++ tests proving safe `FlgH` round-trip on both a synthetic virgin fixture and a disposable copy of the owner baseline (originals untouched).
- Empirical report confirming exactly which scene flags, `SP*`, `REPN_*`, endings (`ENDLIST.INI`: `23`), and `AllClear` flags are read, written, and validated by the port.

---

## REQ-003 — KTRF infrastructure audit, compatibility, and reuse (`cross-days.ktnroute`)

### 1. Origin
- Permanent requirement established by the owner and ChatGPT during A3 review (`2026-11-24`), requiring Cross Days not to reinvent Kotonoha's validated routing infrastructure and to evaluate KTRF reuse and future generation of `games/cross-days/game-assets/cross-days.ktnroute` strictly on evidence.

### 2. Description and scope
- Perform a complete read-only audit of Kotonoha's existing KTRF infrastructure (`lib/include/Kotonoha/parsers/Ktrf*.h`, `lib/include/Kotonoha/routing/Ktrf*.h`, `lib/src/parsers/Ktrf*.cpp`, `lib/src/routing/Ktrf*.cpp`, `lib/include/Kotonoha/script/KtrfScript.hpp`, `games/school-days/`, and Android packaging).
- Distinguish clearly between what is **100% generic and reusable in `lib/`** (KTRF `0.1` binary container, 14-section typed-core parser/validator, `Kotonoha_KtrfBuild`, `KtrfRuntime`, `KtrfRouter`, `KtrfAdapter`) versus what is **School Days HQ-specific** (`SchoolDaysKtrfProfile`, `SchoolDaysBackRules`, `SchoolDaysRouteMapOracle`, `SchoolDaysPersistence`, `SchoolDaysReplayModel`, `school-days-hq.ktnroute`).
- Design a deterministic, versionable, non-proprietary pipeline to generate, validate, and consume the future `games/cross-days/game-assets/cross-days.ktnroute` after full static RE of `RouteProc.dll` + `Script.GPK` (stage **R5**).

### 3. Objective acceptance criteria
1. Complete source-backed audit of format version, sections (`META`, `STRS`, `NSPC`, `FEAT`, `ENTR`, `VARS`, `RSRC`, `HOOK`, `ENDG`, `EXPR`, `EFFT`, `CHOI`, `NODE`, `TRAN`, plus optional `EXTN`/`DBUG`), supported expression operators (`eq`, `ne`, `gt`, `le`, `and`, `or`), real limitations (e.g., `KtrfAdapter` enforces `argument_count == 0` on hooks; no dedicated `ROUTE`/`SP` sections), and Windows + Android compatibility via `SDLFileSource` + `kotonoha_preload_asset`.
2. Rigorous **KTRF × Cross Days** compatibility matrix separating direct reuse, Cross Days-specific profile layers (`overflow.cross-days` under `games/cross-days/`), and any potential backward-compatible engine extension (only if proven necessary in R5).
3. Deterministic generation proposal for `games/cross-days/game-assets/cross-days.ktnroute` from `RouteProc.dll` static evidence + `Script.GPK` metadata + `Ini.GPK` (`ENDLIST.INI` = `23` endings; `FEELINGSCRIPT.INI`/`STANDERDSCRIPT.INI` = `4` feeling flags `999`/`998`/`000`/`997`), never reusing School Days HQ data.
4. Explicit, assumption-free reconciliation between `2,031` `.ORS` entries in `Script.GPK`, `_GetScriptMax@0 = 1,679`, and `1,681` scene keys observed in the preserved `GlobalFlag.DAT`.

### 4. Safety and integrity constraints
- **Never** modify `games/school-days/game-assets/school-days-hq.ktnroute`, `games/school-days/`, or `lib/` during A3.1 or without explicit authorization and full School Days HQ regression testing.
- **Never** introduce Cross Days-specific names, constants, or profiles into `lib/` (keep `overflow.cross-days` isolated in `games/cross-days/`).
- **Never** embed narrative text, dialogue, or commercial content inside `cross-days.ktnroute` (only logical routing graph, technical IDs, expressions, effects, hooks, and scene locators).
- **Never** reuse School Days HQ scene tables, `SP` checkpoints, or flags as Cross Days data.
- Always enforce the real Python-oracle safety bounds (`16 MiB` compressed index / `32 MiB` decoded index) when reading GPKs.

### 5. Dependencies
- **R5 (full static RE of `RouteProc.dll` MDF vs 385K + `Script.GPK`):** verified extraction of `_GetNextScriptFile@8`, `_GetBackScriptFile@8`, `_CheckScript@8`, `_GetRouteMapPage@8`, `_GetStory@4`, `_ZeroReset@4`, callbacks `00`/`2C`/`38` (or Cross Days equivalents), and actual scene/`SP` tables.
- Verification of whether `KtrfRuntime`'s 6 current operators (`eq`, `ne`, `gt`, `le`, `and`, `or`) and 0-arg hooks suffice for Cross Days or require a backward-compatible extension in `lib/`.

### 6. Current status
- **AUDITED & SPECIFIED (A3.1):** the entire KTRF stack in `lib/` and `games/school-days/` has been audited directly from source; metadata for `school-days-hq.ktnroute` (`1,767,012 B`, SHA-256 `55783083...`) and Cross Days `Ini.GPK`/`Script.GPK` has been inspected; **no `cross-days.ktnroute` generated yet** (awaits R5).

### 7. Responsible implementation stage
- **A3.1** (audit and strategy — completed), **R5** (formal extraction of `RouteProc.dll` rules + `Script.GPK` reconciliation), and **A4+ (KTRF Routing Milestone)** for deterministic generation of `games/cross-days/game-assets/cross-days.ktnroute`, `CrossDaysKtrfProfile`/`CrossDaysKtrfSession` under `games/cross-days/`, and Windows + Android cross-validation.

### 8. Required completion evidence
- Reproducible deterministic generator (repeated runs emit the exact same SHA-256) with unit tests.
- `Kotonoha_KtrfValidateDocument()` and `Kotonoha_KtrfValidateTypedCore()` accepting `cross-days.ktnroute` with `0` errors.
- Differential verification of transitions, endings (`23`), feelings (`4` flags), `SP` checkpoints, and completion computation (`_GetScriptMax@0 = 1,679`) against `RouteProc.dll` rules while keeping 100% of School Days HQ CTest suites green.

---

## REQ-004 — Custom ASS/`libass` subtitles and narrative localization independent of `FONTDATA.DAT`

### 1. Origin
- Permanent owner directive added to stage A3.1 (`L-0073`/`L-0074`, `2026-11-24`), requiring the future Cross Days port to use Kotonoha's existing custom subtitle (`ASS`/`libass`) and narrative localization infrastructure instead of relying on the original `FONTDATA.DAT`-based dialogue renderer.

### 2. Description and scope
- Reuse Kotonoha's generic engine infrastructure in `lib/` (`SubtitleScene`, `AssStyle`, `ForcedSubtitleRenderer`, `Translation`, 24-fps `Kotonoha_SceneTick`) for dialogue rendering across **Windows and Android** with shared logic, without duplicating the School Days HQ subtitle system.
- Author a dedicated `games/cross-days/game-assets/styles.ass` with individual styles and colors for Cross Days characters (`88` distinct `PrintText` speaker tags and `93` `PlayVoice` short codes observed across all `2,031` retail `.ORS` files), preserving canonical speaker identity regardless of the selected narrative translation.
- **Strict separation of mechanisms:** UI localization (`REQ-001`) and narrative translation (`REQ-004`) must remain **independent and mutually compatible**.
- When no narrative translation is selected, **preserve and display the original Japanese text** (faithfully converted from CP932/Shift-JIS to UTF-8).
- Support full Unicode (Japanese, Latin/diacritics for English/Spanish/Portuguese, Cyrillic, CJK) via `libass` + `SDL_ttf` + bundled/system fonts (`FileResolver`, Android `SystemFontFile.java`, Windows CJK fallback).
- Reuse the JSON translation backend (`Kotonoha::Translation` + `@ors:<ordinal>:<slot>` contextual keys) and future narrative GPK translation pack architecture while respecting Cross Days' verified structural differences (`quoted-comma` CP932 ORS records, 2-field `EndRoll`, `\n` line breaks in `4,402` lines, and no LxH DLC).
- Preserve exact original 24-fps synchronization (`max_frame = 23`) across dialogue (`PrintText`), voices (`PlayVoice`), video (`PlayMovie`), SFX/BGM, fades (`BlackFade`/`WhiteFade`), `MoveSom`, and choices (`SetSELECT`), along with clean integration with `BackLog`, `Replay`, `Save`/`Load`, `Skip`/`SuperSkip`, and `TextView`.
- **`FONTDATA.DAT`:** **must not** be a mandatory dependency for dialogue rendering. It remains preserved and documented (`48×48` RLE, `22,421/22,421` glyphs validated in A3) as an original-game technical reference for any auxiliary functions or fidelity verification.

### 3. Objective acceptance criteria
1. Cross Days `.ORS` dialogue renders through `Kotonoha::SubtitleScene` (`libass`) using `games/cross-days/game-assets/styles.ass`, with zero mandatory dependency on `FONTDATA.DAT`.
2. With no narrative translation selected, all dialogue and choices display the original Japanese text from the 21 retail GPKs (faithful CP932 → UTF-8 conversion and `\n` → `\N` ASS break normalization).
3. With a narrative translation active (node-scoped/`@ors:<ordinal>:<slot>` JSON or compatible translation GPK), switching narrative languages preserves per-character `styles.ass` colors and remains completely independent from UI localization (`REQ-001`).
4. Full Unicode rendering validated on Windows and Android for Japanese, English, Portuguese (`pt-BR`), Spanish (`es`), and other engine-supported scripts.
5. Verified 24-fps synchronization with `PlayMovie`/`PlayVoice`/`SetSELECT`/fades and confirmed integration with `TextView=Off`, `BackLog` (including scene-change truncation), `Replay`, `Save`/`Load`, and `Skip`/`SuperSkip`.

### 4. Safety and integrity constraints
- **Never** modify `games/school-days/game-assets/styles.ass`, `lib/`, or `games/school-days/` during A3.1 or without full School Days HQ regression testing.
- **Never** copy School Days HQ character styles or LxH DLC logic into Cross Days.
- **Never** commit extracted commercial dialogue from `Script.GPK` into Git, `styles.ass`, or public fixtures.
- Retain all A2–A3 technical documentation of `FONTDATA.DAT` intact.

### 5. Dependencies
- Dedicated or extended parser for Cross Days' `quoted-comma` / CP932 ORS syntax (`111,170` lines across `2,031` files, 2-field `EndRoll`, `\n` → `\N`) preserving 100% compatibility of the existing TAB/UTF-8 parser in [Ors.cpp](../../../lib/src/parsers/Ors.cpp) for School Days HQ.
- Full speaker-tag (`88` `PrintText` labels) and voice-code (`93` `PlayVoice` short codes) mapping in stage R3 to author `games/cross-days/game-assets/styles.ass`.
- Integration with `cross-days.ktnroute` (`REQ-003`) for stable `nodeId` addressing in JSON translations.

### 6. Current status
- **AUDITED & SPECIFIED (A3.1):** the entire subtitle and localization stack in `lib/`, `games/school-days/`, and Android has been audited directly from source; structural census of all `2,031` Cross Days `.ORS` files (`111,170` lines) confirmed `quoted-comma` CP932 format, 24 fps, `13` commands (`0` unknown), `88` speakers, `93` voice codes, and `4,402` `\n` line breaks; **0 C++ code implemented**.

### 7. Responsible implementation stage
- **A4 Milestone 2** (isolated `quoted-comma`/CP932 ORS parser in `games/cross-days/` + initial `styles.ass` + synthetic `SubtitleScene`/`Translation` tests), **A4 Milestone 4** (Unicode `BackLog`/choices integrated with native UI and dual-baseline persistence), and **A4 Milestone 5+** (full audio/video sync, `Replay`, `Save`/`Load`, `Skip`, and multi-language JSON/GPK backend across Windows + Android).

### 8. Required completion evidence
- Synthetic C++ tests covering: `quoted-comma` CP932 → UTF-8 ORS parsing (`\n` → `\N`), `AssStyle::load` on `games/cross-days/game-assets/styles.ass`, per-speaker color preservation across translation switches, original Japanese preservation with no translation active, and fail-closed rejection of malformed JSON/GPK packs.
- 24-fps sync tests (`TextView`, `BackLog`, `Replay`, `Save`/`Load`, `Skip`, choices) and real-GPU visual verification (Windows) plus Android hardware QA, keeping 100% of School Days HQ CTest suites green.

---

## REQ-005 — Visual and behavioral parity with original Cross Days

### 1. Origin
- Permanent owner directive established after the first human QA of the experimental A4-M5 build (`L-0085`, `2026-11-24`), where PowerShell startup, crash-free boot, experimental button mechanics, New Game, smooth video playback, and initial choices passed, while **visual UI fidelity** (explicit rejection of invented generic rectangular panels/buttons and technical counters) and **audio continuity across natural scene transitions** failed.
- **Core directive:** we are porting original Cross Days to the Kotonoha v3 engine — we are **not** creating a new Cross Days, visual remake, reinterpretation, or free adaptation.

### 2. Description and scope
- The player must recognize the authentic original Cross Days experience when using the port, without arbitrary alterations to interface appearance, organization, positioning, assets, animations, sound effects, timing, navigation, or presentation.
- Internal architecture may be modern, modular, and different from the original engine (C++17, SDL3, FFmpeg, KTRF), but **all observable appearance and behavior** must remain equivalent to the original game.
- **Permitted differences (exclusively those explicitly authorized by the owner):**
  1. Use of the Kotonoha v3 engine;
  2. Use of KTRF as internal routing infrastructure (`REQ-003`);
  3. Integrated native English UI per `REQ-001` (faithfully reproducing original visual identity and combined English-patch functionality on the 21 untouched retail GPKs without requiring the 4 patch files);
  4. Custom ASS/`libass` subtitles per `REQ-004` (without mandatory `FONTDATA.DAT` for dialogues, preserving original dialogue timing, events, and display conditions);
  5. Universal localization infrastructure;
  6. Cross-platform portability (Windows, Android, etc.);
  7. Technical fixes explicitly approved by the owner.
- **Forbidden:** introducing other perceptible alterations on the developer's/agent's own initiative, replacing original UI with generic SDL3/TTF panels, or displaying diagnostic/technical counters in the default player UI (debug data belongs strictly in explicitly enabled diagnostic tools).

### 3. Objective acceptance criteria
1. All original UI screens (`Title`, `Save`, `Load`, `Replay`, `RouteMap`, `BackLog`, `Options`, `SomCon`, `Exit`, `MenuBar`, popups, telops, choices, credits, loading states) use the exact Layer 1/Layer 2 assets, coordinates, scaling, visual states (`normal`/`hover`/`pressed`/`disabled`), SFX, animations, fades, composition order, callbacks, and resolution rules proven by static RE of the original binaries and GPKs.
2. **Full reproduction of the original Cross Days choice system (`L-0095`, mandatory across all compactions/handoffs):** it is expressly **forbidden** to substitute the choice system with an invented generic UI merely because KTRF routes the outcome correctly. The port must faithfully reproduce the original resources, layout, variants (`SELECT_1`/`SELECT_2`/`FULL`/`NOTE`), rendering (sprites/primitives/text), animations/fades, countdown timer clock, mouse/keyboard interaction, SFX (confirm, cancel, timeout), MenuBar/Pause/Skip/Back/speed interaction, and narrative side effects of `CrossDays.exe`'s original choice system. Authorized `REQ-004` subtitle/narrative localization infrastructure replaces only the option text when a translation is active, without altering presentation, layout, duration, or original behavior.
3. **UI audio parity (`L-0091`/`L-0092`, updated with owner authorization `QA-A6R5-MENUBAR-01` in `L-0103`/`L-0104`):** every UI sound effect (`SeCancel`/`0`, `SeSelect`/`1`, `SeClick`/`2`) reproduces strictly the event matrix proven via Ghidra 12.2 on `SystemMenu.dll`, `SysENGMenu.dll`, and `CrossDays.exe` — including complete silence on hover across all 7 full-screen menus (`Title`, `Save`, `Load`, `Replay`, `RouteMap`, `BackLog`, `Options`), `SomCon`, and `SetSELECT`, **plus the owner-authorized MenuBar-only 41-note cyclic hover chime sequence (`Bgm/CD_BGM/cdbgm03_01..41.ogg`, `FUN_1000ee90`/`0x1000dc30`/`0x1000c9c0`/`host+0x44` `0x412c60`, 8-slot `SeVolume` concurrent pool, fixed `1.0x`, wrap `41 -> 01`, disabled buttons silent)**, silence on arrow-key navigation, BackLog mouse wheel, and clicks on locked/empty/disabled controls, `SeClick` on valid button clicks (including `CLOSE` and `NO`), `SeCancel` on RMB/ESC and choice cancel, and `SeSelect` exclusively on `SetSELECT` choice confirmation.
4. Observable behavior across all audited subsystems/flows in A5-D and A6 (including original `1000 ms` `START -> Gameplay` linear fade-to-black & Title entrance fade-in, zero-flash scene transitions without artificial fades, original `ImageChar` + `Voice` ABC mouth animation, and voice/BGM/SE/video continuity across natural scene transitions, Skip, Back, and Load) matches proven original game behavior.
5. Passing unit/E2E automated tests never substitutes for verified visual, audio, and behavioral parity against original evidence and human QA.

### 4. Safety and integrity constraints
- Preserve `REQ-001`..`REQ-004`, the 21 untouched retail GPKs, personal saves, and `GlobalFlag.DAT`.
- Never redistribute proprietary assets without rights review; never assume original behavior without verifiable static evidence; record gaps before inventing any visual solution.
- Never use the port's own current implementation as an oracle for itself.

### 5. Current status and responsible stage
- **IMPLEMENTED & INDEPENDENTLY AUDITED THROUGH A6-R20 (`L-0091`..`L-0132`):** layered parity, root-cause mouse/hitbox/DPI fix, exact binary-proven sprites (`OPTION_CHIP` MIN/MAX, `REPLAY_THM` hover, `MENUBAR_CHIP` disabled + `BACKLOG`, `ROUTEMAP*_CHIP` orbs), original choice system (`SetSELECT`), owner-approved MenuBar-only 41-note cyclic `cdbgm03_01..41.ogg` chimes (8-slot saturation unconditional index advance proven via `0x1000dc30`/`0x412c60`), exact restoration of `Skip`/`SuperSkip`/`x1..x32` speeds across Baselines A/B/C, complete 3-stage `START -> Gameplay` transition (`50 ms` `BlackHoldInit` and `0.15 s` last-frame retention preserved explicitly as engineering heuristics), exact `FUN_00417a80` manual scene transitions (`1000 -> 100 -> 1000 ms`) preserving `0 ms` zero-flash natural `[Next]`, window close interception (`X` / `Alt+F4` / `WM_CLOSE` / `Ctrl+Q` -> `ExitConfirm` with ZERO `lib/` edits), original `BaseSheet` (`500/750/500/0 ms`), exact BackLog `0x10003640` `+-3` step, **SomCon permanently preserved as `OWNER_EXCLUDED_FEATURE` (`SUB-30` + `0x1000b500`; `3` historical `SUB-30` `U5` hooks downgraded to `U3` in A6-R20)**, `InputIdleCursorManager` (`3000 ms`), Replay RMB/ESC exit, `SLog::ClearHistory` (production KTRF untouched), strict `SaveVersion 0.0f` `legacy_identification_heuristic` + atomic `GlobalFlag.DAT`, 18-key `Config.DAT` (`[UseAgate]="0"` passive), **`SUB-17` strictly kept at `PENDING_LEVEL3_PCM_VALIDATION`** (`a6-r18-pcm-ringtap-final-proposal.json`; `<0.001%` DEV impact unmeasured hypothesis; ZERO `lib/` edits), `SUB-14` ABC mouth animation, `SUB-15` 4-grid viewport/ASS safety, ALL `31` routes / `23/23` clean endings verified live in C++ KTRF VM, **A6-R20 v2.0.0 Retroactive Semantic Certification (`1,463/1,463` v2.0.0 certificates covering 100% of `U4+` + `6` STL `U3`, `0` uncertified `U4+`, `0` non-applicable `U5`; `0x407be0` corrected to `D3D9MonitorTracker::DetectWindowMonitorChange_0x407be0` [`U5 -> U4`]; `0x423700` `SetVolumeDb` fully reconstructed & promoted [`U4 -> U5`]; `819` historical/inflated `U5` honestly downgraded + `15` opaque `SUB-01` `U4 -> U3` + `308` templated A6-R19 `U4` flagged `SEMANTIC_REVIEW_PENDING`; `1,073` queued with exact REF-IDs for A6-R21; `DIM-6 Evidence Reliability = PARTIAL`)**, cold-vs-warm timing root cause proven (`dummy` warm `558 ms < 624 ms` cold; real Windows `Engine::Engine()` `+2000 ms` device reopen on cycles `>=2`), and **`37/37` CTests (`0` bare `assert()`, `0` `[SKIP]`) + `28/28` Python tests (incl. `-O`) + `35/35` Release/Debug models (`53` `static_assert`s) + `27/27` reliability controls (`16` negative mutations + `2` baseline + `9` `CERT-NEG-1..9`) + `98.95%` revised applicable `U4+` (`1,420/1,435`) + `14.63%` strictly individually certified `U5` (`210/1,435`, 100% `INTEGRATION_VERIFIED`)**; final project completion NOT declared; owner real-GPU, Windows OS DPI & audible QA remains mandatory (last human-QA-approved baseline remains `A6-R7`).

---

## REQ-006 — Systematic Reverse Engineering, traceability, and independent validation (`L-0093`)

### 1. Origin
- Permanent requirement established by the owner and ChatGPT in the A6 authorization (`L-0093`, `2026-11-25`): no relevant Cross Days behavior may be claimed faithful to the original without corresponding static/binary evidence and independent validation.

### 2. Description and scope
- Conduct systematic reverse engineering by module (`CrossDays.exe`, `SystemMenu.dll`, `RouteProc.dll`, `CrossDaysENG.exe`, `SysENGMenu.dll`), class, vtable, structure, state machine, static table, and ORS command across incremental milestones (`A6-R0`..`A6-R8`), keeping raw proprietary pseudocode and dumps strictly in private `D:\Dev\_research\CrossDays-Laboratory-20261123\`.
- Maintain reproducible, deduplicated verifiable denominators, explicit function classification (game, engine, CRT, third-party, unreachable), `U0`..`U5` maturity levels, and **18 independent metrics** in private `RE_PROGRESS.json` (no arbitrary global percentage, no premature `U4`/`U5` promotion).
- Build independent differential tests from contracts derived directly from original evidence (never using Kotonoha's current implementation as its own oracle), cross-checking critical interpretations against x86 assembly.
- Keep a separate documentary protocol for potential future dynamic validation; **zero** retail execution, Frida, or protection bypass is permitted without separate explicit owner authorization.

---

## Permanent technical alignment notes (A3.1 / A5 / A6)

1. **GPK provider bounds:** the C++17 contract (`StkPidxFormatConfig`) must strictly use **`16 MiB`** (`maxCompressedIndexBytes`) and **`32 MiB`** (`maxDecodedIndexBytes`), matching the Python oracle [inspect_cross_days_index.py](../tools/inspect_cross_days_index.py) (correcting the `32 MiB / 64 MiB` discrepancy written in A3 prose).
2. **Status rigor:** always separate `OBSERVED`, `HYPOTHESIS`, `SPECIFIED`, `REPRODUCED`, and `VALIDATED`, and explicitly separate mocked-data menu prototypes from functional runtime menus.
3. **Open `RouteProc.dll` differences:** the remaining `.text` diffs between `REF-DLL-ROUTE-MDF` (`380,928 B`) and `REF-DLL-ROUTE-385K` (`385,024 B`) remain open for stage R5 and must be audited before compiling `cross-days.ktnroute`.
4. **Role of `FONTDATA.DAT` post-`REQ-004`:** no longer a blocking prerequisite for narrative dialogue rendering (delegated to `SubtitleScene`/ASS/`libass`), while remaining documented and preserved as an original-game technical reference for any auxiliary uses.
