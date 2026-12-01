# School Days HQ

**English (US)** | [Português (Brasil)](README.pt-BR.md)

Original media/script playback, native menus, save flow, and focused retail-parity work.

**Status:** Retail parity and complete route/ending validation are still incomplete.

## Build

```sh
cmake -S . -B build -DKOTONOHA_BUILD_SCHOOL_DAYS=ON
cmake --build build --target SchoolDays
```

## Game data

Provide the original licensed GPK packs. The custom Windows Display Options UI uses separate user-authored artwork.
Use the launcher or pass `--school-days /path/to/game-data` to the executable. Never commit commercial game files.

### Private DEV and DIST packages

DEV retains the Kotonoha startup presentation; DIST skips it, retaining the
original game logo. On Windows, a locally extracted, licensed retail icon can
be selected using `-DKOTONOHA_SCHOOL_DAYS_WINDOWS_ICON_SOURCE=/path/to/SchoolDays.ico`.
On Android, `-PschoolDaysIconSource=/path/to/SchoolDays.png` selects the
corresponding local icon. These are optional private build inputs, not Git assets.

For an authorized private Android DIST build, set
`-PschoolDaysProvisioningSource=/path/to/SchoolDaysHQ` to a local directory
containing the approved `game-assets/` (route, styles and forced subtitles)
and `translations/` (JSON and translated scripts). Only the allowlisted files
are bundled; original `Packs/` must remain external. After the user grants
Android storage access, DIST prepares `Download/SchoolDaysHQ`, copying only
missing files. A previously selected Storage Access Framework folder remains
authoritative. No existing translation, pack, save or configuration is replaced.
Without the private provisioning input, the ordinary external-folder workflow
remains available. Do not publish binaries containing unlicensed assets.

## GPK index compatibility

The GPK reader now accepts zero padding after a decoded PIDX terminator and
unused physical gaps between archive entries or before the index. It continues
to reject overlapping entry ranges, nonzero terminator garbage, and out-of-bounds
data. This behavior was cross-checked against the MIT-licensed
[DaysEngine GPK reader](https://github.com/superboo07/DaysEngine/tree/master/crates/days-gpk)
without introducing a Rust dependency.

These regression tests use synthetic archives. Compatibility with other
FILMEngine games (Shiny Days/Cross Days) is **not** implied: key discovery, pack
layout and runtime differences remain separate work. Retail-game verification
must still be performed with the user's own legally obtained data.

## Detailed research

[Concise support status](STATUS.md) · [Detailed port research](PORT_STATUS.md). Historical results are specific to the reference assets/revision and may contain superseded implementation notes.

[Research index](docs/README.md) and [custom Display Options assets](display-options/README.md).

[Build guides](../../docs/BUILD_GUIDES.md) · [Port index](../README.md)
