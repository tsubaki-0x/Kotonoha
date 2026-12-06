# L1 — Cross Days GPK index compatibility

**Status (2026-11-23): original indices decoded; no working game port yet.** The append-only [universal journal](LABORATORY.pt-BR.md) records evidence, failures, corrections, and follow-up actions.

## Confirmed discoveries

All 21 original retail Cross Days GPKs have the same 32-byte `STKFile0PIDX`/`STKFile0PACKFILE` footer structure as School Days HQ. The initial **5,120-byte embedded PE32/.NET stub** also matches exactly between retail packs of the two games.

The initial School Days index decoder failed only because it used **School Days' XOR key**. Both the original `CrossDays.exe` and third-party English `CrossDaysENG.exe` contain the same Cross Days 16-byte `CIPHERCODE` immediately preceding the ASCII `[Company]="Overflow"` configuration marker. The Cross Days key is:

```text
56 7C 1B 90 B6 FE 3F DB B6 06 79 EA CC 11 A0 4F
```

Using this 16-byte repeating XOR key, LE32 expanded-index length and zlib, **all 21 retail indices** decode with exact sizes. Their entries have valid UTF-16 names, non-overlapping physical ranges, safe inline prefixes, recognized RAW/DFLT modes, and terminated indices.

The complete original set has **74,742 entries**: 72,703 RAW records in 19 packs and 2,039 DFLT records in `Ini.GPK` (8) and `Script.GPK` (2,031). Retail entry version fields are 0/0 with zero reserved field.

The third-party English patch supplies two *patch* packs:
- `Ex01.gpk`: 110 RAW entries, version 0/0, terminator present.
- `Ini.gpk`: 8 DFLT entries, version 11/1, **no index terminator**; only lenient investigation mode accepts it. It is not a substitute for the original retail `Ini.GPK` in our port.

These patch facts do not establish exactly what the user's separately installed patch changed.

## Reuse and limitations

`SchoolDaysGpkIndex` and `SchoolDaysGpkArchive` are structurally close enough to serve as a starting point. A generic configurable GPK index cipher and separate game-specific 21-pack inventory should be investigated, with Windows and School Days regressions before engine changes. Use existing read-only VFS/`LayeredMount` for external English-only presentation overlays, never by rewriting original retail packs.

**Not yet proven:** actual entry-body decompression, script/scene semantics, media formats, timing, choices, saves, replay or full menu functionality. No EXE has been modified or executed during these static experiments.

The script `tools/inspect_cross_days_index.py` validates bounded index metadata (and optionally checks the key embedded in the original retail EXE). It never extracts proprietary content. Run the five original synthetic probe tests and nine new synthetic index tests; then use the CLI example in the [Portuguese report](L1_GPK_COMPATIBILITY.pt-BR.md).

The original game resources must stay private and unmodified. Never commit GPK, MDF, EXE, DLL, extracted translation artwork, scripts, or saves.

## Next

Confirm a few entry-body reads in a private bounded environment, identify the original menu asset resolution via Ghidra, and develop a Cross Days provider that mounts 21 untouched retail packs with an English-only UI overlay. Distinguish this new Kotonoha port from any future optional runtime shim for the original Windows EXE.