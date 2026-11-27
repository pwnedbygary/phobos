# Cartouche 3D Console & Media Assets

Phobos uses 3D hardware consoles, handhelds, cartridges, and discs from **Cartouche** ([Hakimba/cartouche](https://github.com/Hakimba/cartouche)) as the de-facto launcher UI pipeline (`UiEffects.CARTOUCHE`).

- **Upstream repository:** `https://github.com/Hakimba/cartouche`
- **Pinned commit:** `6698c1314353d6d210e36b278a7344ad2ac665a2`
- **Upstream license:** GNU General Public License v3.0 or later (`GPL-3.0-or-later`)
- **Asset manifest:** [`tools/cartouche/MANIFEST.json`](../../tools/cartouche/MANIFEST.json)

Only platforms actually emulated by Phobos are imported. Systems Phobos does not emulate (`dreamcast`, `ds_lite`, `gc`, `ps2_fat`, `ps2_slim`, `ps2_dvd`, `psvita`, `switch`, `wii`, `xbox`, `xbox360`) were intentionally excluded.

---

## Console & Handheld GLBs (`android/app/src/main/assets/carts/consoles/`)

### 1. CC-BY-4.0 Sketchfab Models (7 consoles)

Imported and optimized via `tools/cartouche/import_cartouche_consoles.py` with all textures converted to PNG, downscaled to a maximum dimension of `512x512`, and packed directly into the GLB binary chunk (zero external URIs).

| `modelId` | Phobos Platform | Triangles | Size (bytes) | Attribution (CC-BY-4.0) |
|---|---|---:|---:|---|
| `nes` | Famicom | 6,564 | 1,142,884 | This work is based on "NES Console and Controller" (<https://sketchfab.com/3d-models/nes-console-and-controller-ffd427134d5e44b4850628030aa66236>) by Daz (<https://sketchfab.com/Darren.Hogan>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |
| `snes` | Super Famicom | 5,994 | 1,036,252 | This work is based on "Super Retro Game Console" (<https://sketchfab.com/3d-models/super-retro-game-console-d672d0ac1d6a4d238314d6675f8f92b2>) by ELIZION (<https://sketchfab.com/ELIZION>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |
| `megadrive` | Mega Drive | 9,489 | 944,612 | This work is based on "Sega_Genesis" (<https://sketchfab.com/3d-models/sega-genesis-d1487aa8b216490ba7c414b95531479e>) by kaveshkoli3 (<https://sketchfab.com/kaveshkoli3>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |
| `mastersystem` | Master System | 9,481 | 1,245,756 | This work is based on "Sega Master System" (<https://sketchfab.com/3d-models/sega-master-system-0ec998c9b9de4e7f956cab56bbca3c0f>) by dark_igorek (<https://sketchfab.com/dark_igorek>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |
| `gbc` | Game Boy Color | 9,426 | 1,356,968 | This work is based on "Game Boy Color" (<https://sketchfab.com/3d-models/game-boy-color-03c6fe28d45244d2acd55486e3cfee19>) by Wikiti (<https://sketchfab.com/wikiti>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |
| `gba_sp` | Game Boy Advance | 10,902 | 1,233,584 | This work is based on "Gameboy Advance SP" (<https://sketchfab.com/3d-models/gameboy-advance-sp-18c9688eaa8f4903a940c105242df15f>) by thegraphicsgeek (<https://sketchfab.com/thegraphicsgeek>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |
| `psp` | PlayStation Portable | 10,436 | 1,005,692 | This work is based on "Sony PSP" (<https://sketchfab.com/3d-models/sony-psp-dca89d10ec304d0cab76837750df7761>) by Ilya Ostrovsky (<https://sketchfab.com/strov>) licensed under CC-BY-4.0 (<http://creativecommons.org/licenses/by/4.0/>) |

### 2. Godot-Exported Cartouche Consoles (4 consoles, GPL-3.0-or-later)

Exported from Cartouche's Godot scenes via headless Godot 4.7.2-stable (`tools/cartouche/export_cartouche_godot.py`):

| `modelId` | Role in Phobos | Triangles | Size (bytes) |
|---|---|---:|---:|
| `gb` | Game Boy console GLB | 9,908 | 618,760 |
| `gba` | Optional original AGB-001 GBA console GLB | 10,202 | 543,020 |
| `n64` | Nintendo 64 console GLB | 8,824 | 509,680 |
| `psx` | PlayStation console GLB | 10,332 | 530,836 |

---

## Physical Media GLBs (`carts/` and `discs/`, GPL-3.0-or-later)

Exported from Cartouche's Godot media scenes via `tools/cartouche/export_cartouche_godot.py`. Post-processing normalizes material names (`Label` -> `label`, `Shell` -> `shell` or `hub`, `Mirror` -> `disc`), embeds all images with zero external URIs, and flips the `label` UV V coordinate (`v = 1.0 - v`) to match Phobos's Filament label texture convention (`CartMaterials.kt`). Both `discs/psx.glb` and `discs/cd.glb` derive from Cartouche's `ps1_cd` scene (`CartMaterials.kt` styles `psx` in obsidian black metallic and `cd` in optical silver).

- **Cartridges (`carts/`):** `famicom.glb`, `sfc.glb`, `gb.glb`, `gbc.glb`, `gba.glb`, `n64.glb`, `sms.glb`, `md.glb`
- **Discs (`discs/`):** `psx.glb`, `cd.glb`

Existing Phobos shells (`aes`, `hucard`, `small`, `a26`, `pcb`, `tape`, `gba-badge`, `gba-lines`, `minidisc`) remain alongside these for platforms outside Cartouche's media set.

---

## Adding Remaining Platforms via Blender

The remaining **24 Library platforms** (plus `ZX Spectrum 128`, 25 entries in `ConsoleModels.kt` with `modelId = null`) currently render their 3D cartridge/disc/PCB (or hardware plate) on the studio stage until artist-made, watertight Blender models are supplied:

`Super Game Boy`, `SG-1000`, `Mega 32X`, `Game Gear`, `Mega CD`, `Mega CD 32X`, `Neo Geo`, `Neo Geo CD`, `Neo Geo Pocket`, `Neo Geo Pocket Color`, `PC Engine`, `PC Engine CD`, `SuperGrafx`, `WonderSwan`, `WonderSwan Color`, `Pocket Challenge V2`, `Atari 2600`, `ColecoVision`, `MSX`, `MSX2`, `ZX Spectrum` / `ZX Spectrum 128`, `Mega LD`, `PC Engine LD`, `Arcade`.

To drop in a new artist-modeled console GLB:

```bash
python3 tools/cartouche/import_console_glb.py \
  --input path/to/model.glb \
  --id <model_id>
```

The importer validates glTF 2.0 integrity, checks triangle count and manifold/watertight bounds, downscales and embeds textures up to `512x512` PNGs inside the GLB, writes `android/app/src/main/assets/carts/consoles/<model_id>.glb`, and records its SHA-256 and credit in `tools/cartouche/MANIFEST.json`. Afterwards, set `modelId = "<model_id>"` for that platform in `ConsoleModels.kt`.
