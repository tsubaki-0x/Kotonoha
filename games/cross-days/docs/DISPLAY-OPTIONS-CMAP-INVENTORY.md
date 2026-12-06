# Cross Days Options CMAP inventory / Inventário CMAP Options

## Display Options overlay CMAPs — implementation inventory (2026-12-02)

These maps are separate external-overlay assets; they do not alter the retail `OPTION.CMAP` or its ID19 entry. The page and popup each have independent hit maps in all four supported grids. Automated tests verify every expected ID in every map and assert that ID19 is absent.

| Surface | Standard | Wide | Wide Note | Wide Full | IDs |
|---|---:|---:|---:|---:|---|
| Display page | 800×600 | 800×450 | 1024×576 | 1280×720 | 1–17 |
| Display popup | 800×600 | 800×450 | 1024×576 | 1280×720 | 1–10 |

Page IDs: 1 Resolution/Refresh; 2–3 Resizable ON/OFF; 4–5 VSync ON/OFF; 6 Upscaler; 7 Shader preset; 8–14 factor 1x through 4x; 15 DEFAULT; 16 APPLY; 17 CLOSE. Popup IDs 1–7 are the seven visible item rows, 8 Previous, 9 Next, 10 Close. The popup uses a seven-row viewport and a separate scroll offset.

| External asset | Dimensions | Source / use |
|---|---:|---|
| `DISPLAY.PNG` | 800×450 | Private derivative of retail `SOMCON.PNG`; blank content body, retained frame/header/Close |
| `DISPLAY_CHIP.PNG` | 752×276 | Private derivative of retail `SOMCON.PNG`/`SOMCON_SET.PNG`/`SOMCON_CHIP.PNG`/`POPUP_SOMCON.PNG`; transparent-corner pills, baked chevrons, exact 440×22 popup rows, 100×28 popup buttons, crimson active factor tiles, and retail red CLOSE hover at `(649,1,102,34)` |
| `DISPLAY_POPUP.PNG` | 800×450 | Private derivative of retail `POPUP_SOMCON.PNG`; retained logo/frame with cleared message/button area |

`SYSBASE.PNG` is still read from the retail asset provider. The three derivatives and eight CMAPs are stored only in `games/cross-days/game-assets/display-options/`; the GPKs remain unchanged. CMake stages this private overlay beside the `CrossDays` Windows executable.

The original Options CMAP inventory follows unchanged.

Raw bounds in `x,y,w,h` pixels. The table combines the three wide variants from `a5b1-ui-specs.json` with a fresh read-only extraction of `OPTION/OPTION.CMAP` from retail `System.GPK`. All four maps were independently checked for dimensions and pixel IDs; each contains IDs 1-50.

| ID | OPTION.CMAP (800x600) | OPTION_WIDE (800x450) | OPTION_WIDE_NOTE (1024x576) | OPTION_WIDE_FULL (1280x720) |
|---:|---|---|---|---|
| 1 | 109,168,25,25 | 109,93,25,25 | 139,119,32,32 | 174,149,40,40 |
| 2 | 358,168,25,25 | 358,93,25,25 | 458,119,32,32 | 573,149,40,40 |
| 3 | 109,233,25,24 | 109,158,25,24 | 139,202,32,31 | 174,253,40,38 |
| 4 | 358,233,25,24 | 358,158,25,24 | 458,202,32,31 | 573,253,40,38 |
| 5 | 109,295,25,25 | 109,220,25,25 | 139,282,32,32 | 174,352,40,40 |
| 6 | 358,295,25,25 | 358,220,25,25 | 458,282,32,32 | 573,352,40,40 |
| 7 | 42,382,161,33 | 42,307,161,33 | 54,393,206,42 | 67,491,258,53 |
| 8 | 209,382,161,33 | 209,307,161,33 | 267,393,207,42 | 334,491,258,53 |
| 9 | 42,455,161,33 | 42,380,161,33 | 54,486,206,43 | 67,608,258,53 |
| 10 | 209,455,161,33 | 209,380,161,33 | 267,486,207,43 | 334,608,258,53 |
| 11 | 429,165,161,32 | 429,90,161,32 | 549,115,206,41 | 686,144,258,51 |
| 12 | 596,165,161,32 | 596,90,161,32 | 763,115,206,41 | 954,144,257,51 |
| 13 | 429,238,161,32 | 429,163,161,32 | 549,209,206,41 | 686,261,258,51 |
| 14 | 596,238,162,32 | 596,163,162,32 | 763,209,207,41 | 954,261,259,51 |
| 15 | 429,310,161,32 | 429,235,161,32 | 549,301,206,41 | 686,376,258,51 |
| 16 | 596,310,161,32 | 596,235,161,32 | 763,301,206,41 | 954,376,257,51 |
| 17 | 429,383,161,32 | 429,308,161,32 | 549,394,206,41 | 686,493,258,51 |
| 18 | 596,383,161,32 | 596,308,161,32 | 763,394,206,41 | 954,493,257,51 |
| 19 | 429,455,161,32 | 429,380,161,32 | 549,486,206,41 | 686,608,258,51 |
| 20 | 698,86,102,34 | 698,11,102,34 | 893,14,131,44 | 1117,18,163,54 |
| 21 | 140,166,15,29 | 140,91,15,29 | 179,116,19,38 | 224,146,24,46 |
| 22 | 162,166,15,29 | 162,91,15,29 | 207,116,20,38 | 259,146,24,46 |
| 23 | 183,166,15,29 | 183,91,15,29 | 234,116,19,38 | 293,146,24,46 |
| 24 | 205,166,15,29 | 205,91,15,29 | 262,116,20,38 | 328,146,24,46 |
| 25 | 227,166,15,29 | 227,91,15,29 | 291,116,19,38 | 363,146,24,46 |
| 26 | 248,166,15,29 | 248,91,15,29 | 317,116,20,38 | 397,146,24,46 |
| 27 | 270,166,15,29 | 270,91,15,29 | 346,116,19,38 | 432,146,24,46 |
| 28 | 292,166,15,29 | 292,91,15,29 | 374,116,19,38 | 467,146,24,46 |
| 29 | 313,166,15,29 | 313,91,15,29 | 401,116,19,38 | 501,146,24,46 |
| 30 | 335,166,15,29 | 335,91,15,29 | 429,116,19,38 | 536,146,24,46 |
| 31 | 140,230,15,29 | 140,155,15,29 | 179,198,19,37 | 224,248,24,46 |
| 32 | 162,230,15,29 | 162,155,15,29 | 207,198,20,37 | 259,248,24,46 |
| 33 | 183,230,15,29 | 183,155,15,29 | 234,198,19,37 | 293,248,24,46 |
| 34 | 205,230,15,29 | 205,155,15,29 | 262,198,20,37 | 328,248,24,46 |
| 35 | 227,230,15,29 | 227,155,15,29 | 291,198,19,37 | 363,248,24,46 |
| 36 | 248,230,15,29 | 248,155,15,29 | 317,198,20,37 | 397,248,24,46 |
| 37 | 270,230,15,29 | 270,155,15,29 | 346,198,19,37 | 432,248,24,46 |
| 38 | 292,230,15,29 | 292,155,15,29 | 374,198,19,37 | 467,248,24,46 |
| 39 | 313,230,15,29 | 313,155,15,29 | 401,198,19,37 | 501,248,24,46 |
| 40 | 335,230,15,29 | 335,155,15,29 | 429,198,19,37 | 536,248,24,46 |
| 41 | 140,293,15,29 | 140,218,15,29 | 179,279,19,37 | 224,349,24,46 |
| 42 | 162,293,15,29 | 162,218,15,29 | 207,279,20,37 | 259,349,24,46 |
| 43 | 183,293,15,29 | 183,218,15,29 | 234,279,19,37 | 293,349,24,46 |
| 44 | 205,293,15,29 | 205,218,15,29 | 262,279,20,37 | 328,349,24,46 |
| 45 | 227,293,15,29 | 227,218,15,29 | 291,279,19,37 | 363,349,24,46 |
| 46 | 248,293,15,29 | 248,218,15,29 | 317,279,20,37 | 397,349,24,46 |
| 47 | 270,293,15,29 | 270,218,15,29 | 346,279,19,37 | 432,349,24,46 |
| 48 | 292,293,15,29 | 292,218,15,29 | 374,279,19,37 | 467,349,24,46 |
| 49 | 313,293,15,29 | 313,218,15,29 | 401,279,19,37 | 501,349,24,46 |
| 50 | 335,293,15,29 | 335,218,15,29 | 429,279,19,37 | 536,349,24,46 |



## 4:3 extraction provenance and reconciliation

- Source: `D:\Cross Days - Retail Limpo\Packs\System.GPK`, SHA-256 `e2b0084b3d679d179ca2f4b67f8bb246ab80c71176be8b3c08a7b130b4a4d082` (read-only). Footer verified as `STKFile0PIDX` / `STKFile0PACKFILE`; 32-byte trailer declares 2,169-byte index. Index XOR key `56 7c 1b 90 b6 fe 3f db b6 06 79 ea cc 11 a0 4f`; decoded index 9,961 bytes and zlib stream length matched. Exact entry `OPTION/OPTION.CMAP` is RAW, offset 5,173,190, stored length 480,008, inline prefix 2 bytes (`20 03`). Header bytes are `20 03 00 00 58 02 00 00`: two little-endian 16-bit dimensions (800,600), each followed by a zero 16-bit reserved/padding word; numerically equivalent to the current parser reading two little-endian int32 values.
- CMAP parser contract: 8-byte little-endian signed width/height followed by exactly width*height one-byte region IDs. Extracted header is 800x600; raster 480,000 bytes; total 480,008. The four maps each contain IDs 1-50 plus background ID 0; no IDs 1-50 are absent.
- Wide dimensions independently present in JSON: WIDE 800x450; WIDE_NOTE 1024x576; WIDE_FULL 1280x720. Their 50 bboxes were retained from the JSON inventory. 4:3 bboxes in the table were computed from the extracted region raster, using min/max occupied pixel coordinates with inclusive endpoints (`w=maxX-minX+1`, `h=maxY-minY+1`).
- This closes the 4:3 geometry extraction. It does not create a genuine 4:3 screenshot: the inspected candidate Options captures `a4m3-visual-qa/ui_options_en.bmp` and `a4m5-visual-qa/m5e_05_options.bmp` are both 1280x720. The retail `OPTION.PNG` resource is 800x450, not a 4:3 screenshot. Therefore exact 4:3 visual header/glyph placement cannot be validated from an authentic 4:3 capture yet. Use the 800x600 CMAP ID20 bounds below as the authoritative Close hitbox, not the WIDE_FULL header measurement.

## Geometry comparison

- OPTION 4:3 is 800x600, not a scaled alias of 800x450 WIDE: rows 7-10, 11-19 and 21-50 occupy distinct Y bands and the 20 Close rectangle differs materially. Do not derive 4:3 by scaling WIDE.
- WIDE_NOTE/WIDE_FULL remain independent authored rasters. Their bboxes are close to 1.28x/1.6x WIDE with integer rounding differences; use each exact table entry rather than recomputing.
- Retail `OPTION.PNG` extracted for private dimension inspection only: 800x450. No extracted commercial image is added to repository/package.
