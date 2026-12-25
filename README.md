<p align="center">
  <img src="assets/banner.jpg?v=2.2.0" alt="ViceTuner — GTA VI FPS Unlocker, Frame Generation, PS5 ReShade & Live Tuner" width="100%" />
</p>

<p align="center">
  <a href="https://github.com/HSgod/ViceTuner/releases/latest"><img src="https://img.shields.io/github/v/release/HSgod/ViceTuner?style=flat-square&color=ff3b9a&label=version" alt="Latest Version" /></a>
  <a href="https://github.com/HSgod/ViceTuner/releases"><img src="https://img.shields.io/github/downloads/HSgod/ViceTuner/total?style=flat-square&color=ff8a2b&label=downloads" alt="Total Downloads" /></a>
  <img src="https://img.shields.io/badge/PS5%20Base%2FSlim%2FPro-jailbroken-22d3ee?style=flat-square" alt="PS5 Base/Slim/Pro jailbroken" />
  <a href="https://github.com/HSgod/ViceTuner/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/HSgod/ViceTuner/build.yml?branch=main&style=flat-square&label=build%20%26%20tests" alt="Build and Tests" /></a>
  <a href="https://discord.gg/Gv3dtgbc8"><img src="https://img.shields.io/badge/Discord-Join-5865f2?style=flat-square&logo=discord&logoColor=white" alt="Discord" /></a>
  <a href="https://ko-fi.com/hsgod"><img src="https://img.shields.io/badge/Ko--fi-Support-ff5e5b?style=flat-square&logo=kofi&logoColor=white" alt="Ko-fi" /></a>
</p>

# ViceTuner *(formerly GTA VI FPS Unlocker)*

An all-in-one `.elf` runtime payload for jailbroken **PlayStation 5** & **PS5 Pro** consoles combining our **GTA VI FPS Unlocker**, native **PS5 GPU Frame Generation & VRR LFC**, **120 Hz auto-negotiation**, **PS5 ReShade**, **Live Camera FOV & 21:9/32:9 Ultrawide**, **Anti-Downgrade toggles**, **Dynamic Weather**, and an embedded **Web UI (`http://<PS5-IP>:6160`)**—all in a single payload, without modifying any game files on disk.

## Features

| Feature | What you get in-game |
|---|---|
| **FPS Unlocker, DRS & 120 Hz** | Unlock 30 FPS up to `40 / 60 FPS` (or `30 -> 60` / `30 -> 90` / `40 -> 80` / `40 -> 120 FPS` with FrameGen) with exact 1.0x `fwTimer` speed, custom `TAA2U` (Base PS5) / `PSSR` (PS5 Pro) render scale (`res_pct`), **Live Dynamic Resolution Scaling (`drs`)**, `1080p`/`1440p` output, automatic HDMI 120 Hz with 60 Hz fallback (with 30 s wait + `RegisterBuffers2` fallback), **universal 120 FPS in Map menu**, **DualSense `L1 + R1` shortcuts** (30 FPS Minigame toggle, live ReShade preset cycling, live FG mode switch, live Render Scale `%` cycling), `pro_highres`/`base_highres`, and zero-cost AOB fallback. |
| **Native Frame Generation (`fg=1`), Reflex & GPU Post-Processing** | 100% native PS5 Oberon GPU compute shader (`gfx1013`, 64 MB RAM) with **four live-switchable FG modes**: **Low-Latency 2x** (`fg_mode=0`: forward `N -> N+0.5` + DualSense ATW, 0 ms holdback), **Smooth 2x** (`fg_mode=1`, default: zero-stall 4-slot FIFO ring, bidirectional `N-1 <-> N` via real MV + Depth with 3×3 foreground dilation, symmetric 120 Hz/VRR pacing & instant Options/Pause bypass), **MOTION 2x** (`fg_mode=3`, optional Enhanced HUD), and **Smooth 3x** (`fg_mode=2`, `30 -> 90` & `40 -> 120 FPS` on 120 Hz, zero extra VRAM). Includes **PS5 Reflex / Anti-Lag** (`reflex=1`: GPU EOP queue cap, `-15` to `-25 ms` input lag), **Native PS5 GPU RCAS Sharpening** (`fg_sharpness=0..100`), **Depth-Based GPU Effects** (`fg_depth_fx`: Foreground-Only RCAS & Photo-Mode Depth Bokeh DoF), **VRR LFC** (`lfc=1`), and automatic PS5 HDMI VRR detection. |
| **Web UI (`:6160`), Telemetry & Media Tile** | Redesigned PS5-native 4-tab Web UI (**Quick / Tuning / Visuals / System** at `http://<PS5-IP>:6160`) with **hardware-filtered PS5 Fat/Slim & Pro presets** (`CFI-7xxx` / 18 GB / PSSR Pro detection), live **VRR ON/OFF** status badge, **Live Frame-Time Graph**, **CPU/SoC temperatures**, live `/api/diagnostics` & 1-click **Copy/Download Bug Report** (LAN IP auto-redacted), DualSense-friendly `−`/`+` steppers, and a PS5 home Media Tile shortcut. Automatically migrates legacy `/data/gtavi-unlockfps/fps.txt`. |
| **PS5 ReShade & Live Telemetry** | Real-time PostFX calibration—not just simple color tints. Switch between **16 zero-flicker Timecycle profiles** (*Stock, Vice City Neon, Crisp & Clear, Filmic Cinema, Clear Night, Miami Sunset, OLED True Black, Natural Daylight, Gritty Liberty, Neo-Noir B&W, Cyberpunk 2084, 80s VHS Retro, Tropical HDR, Teal & Orange, Vintage Sepia, Emerald Cinema*) and fine-tune **Saturation, Exposure, Color Temperature, and Bloom** plus **4 toggles** (*Vignette, Film Grain, Chromatic Aberration, Lens Distortion*)—all persisted in `config.txt`—alongside a **Live FPS counter**. |
| **Live Camera & World Controls** | Adjust camera FOV (`0.70x–1.40x`) and **21:9 / 32:9 Ultrawide** simultaneously live, toggle **Anti-Downgrade** (Sky Fix, LOD Lock, Action-Mode Quality Lock), and toggle **Dynamic Weather (All 181 Cycles)** (`weather_fix=1`, zero code cave, reversible live). |

## Requirements & Compatibility

* Jailbroken PlayStation 5 or PS5 Pro (firmware up to **14.42**; decrypted FSELF/dump builds run in **Full mode**, while retail PSN/disc copies with hardware XOM `.text` automatically run in safe **XOM Data-Only** mode with FPS Unlock, Auto-FPS Dynamic LOD, Motion Blur, LOD Scale, Output Res, Low Shadows/Reflections/Volumetrics/BVH, Pro PSSR Render Scale & Half-Res RT, and live Web UI FPS telemetry)
* **Grand Theft Auto VI (`PPSA01547`, `PPSA29660`, `PPSA38500` — `v01.000.000` – `v01.003.001`)**
* **Compatible with `VI-Patch` & `CheatRunner`:** FrameGen and VRR LFC run from a clean game-private `.prx` tail (`libc.prx`), and all small `eboot.bin` hooks sit in `0x08F6B400–0x08F6B62F` — completely clear of `VI-Patch`'s `caves.map` (Gyro Aim, Custom Radio, Freecam, Gore, Character Swap, etc.), `RawAim`, and `CheatRunner`. When running alongside `VI-Patch`, simply disable duplicate features (FPS/Res, 120 Hz, Weather Fix, FOV/Ultrawide) in one of the two mods.

## Download

* **Direct download:** Grab the latest prebuilt `ViceTuner_v*.elf` from [**Releases**](https://github.com/HSgod/ViceTuner/releases/latest).
* **PS5 Payload Manager (auto-updates):**
  1. Open **PS5 Payload Manager** -> **Settings** -> enable **Multiple Payload Sources**.
  2. Go to **Manage Sources** -> **+ Add Source**.
  3. Paste:
     ```
     https://raw.githubusercontent.com/HSgod/ViceTuner/main/repo.json
     ```

## Usage

1. Send `ViceTuner_v*.elf` to your PS5 via **PS5 Payload Manager** (PLDMGR), `etaHEN`, or `elfldr` (port `9021`).
2. A PS5 notification appears with your Web UI address: **`ViceTuner v2.4.3` / `Ready at http://<PS5-IP>:6160`**.
3. Open `http://<PS5-IP>:6160` on your phone, PC, or PS5 browser (`http://127.0.0.1:6160`) to pick a 1-click preset (**Quick** tab) or adjust boot options (**Tuning** tab) before launching GTAVI *(or edit `/data/vicetuner/config.txt` directly)*.
4. Launch **GTAVI** *(start the payload **before** launching the game so 120 Hz negotiation, Frame Generation, `TAA2U`/`PSSR` scaling, and boot quality tweaks apply before init)*.
5. Use the **Quick**, **Tuning**, **Visuals**, and **System** tabs live in-game—most options apply instantly without restarting. Sending the payload again automatically replaces any running daemon instance.

## Configuration & Presets

Settings are stored in `/data/vicetuner/config.txt` *(existing `/data/gtavi-unlockfps/fps.txt` configs are migrated automatically on first run)*.

* **[SETUP.md](SETUP.md)** — full list of all config options, `res_pct` resolution reference table, and memory limit guide.
* **[SETTINGS.md](SETTINGS.md)** — ready-to-use presets for **PS5 Fat/Slim** & **PS5 Pro** and how to combine `output_res` with `res_pct`.

Logs are saved to `/data/vicetuner/vicetuner.log`.

## Frame Generation

<p align="center">
  <img src="assets/fg_how_it_works.svg?v=2.2.0" alt="How ViceTuner Dual-Mode Frame Generation Works" width="100%" />
</p>

Enable **`fg=1`** in the Web UI (**Quick** or **Tuning -> Frame Generation & Post-FX**) or `config.txt` **before launching GTAVI** (required at boot to reserve 64 MB from the Main Pool for the 3rd and 4th swapchain buffers (`buf[2]` & `buf[3]`); once launched with `fg=1`, pausing/resuming FG, switching modes, Reflex, ATW, RCAS Sharpness, and Depth Effects all apply live):

* **Mode 1 — `Smooth 2x` (`fg_mode=1`, default — recommended sweet spot for `30 -> 60` & `40 -> 80 FPS`):** Zero-stall 4-slot FIFO ring with bidirectional interpolation (`N-1 <-> N`) using GTA VI's real motion vectors, 3×3 foreground MV dilation, per-slot velocity/depth snapshots with GPU barrier sync, symmetric 120 Hz/VRR pacing (zero-skip `30 -> 60` & `40 -> 80`), dual-buffer `buf[2..3]` ping-pong, uniform RCAS/Depth FX on both real and generated frames, and instant 0-ms Options/Pause bypass on both 60 Hz and 120 Hz displays.
* **Mode 2 — `Low-Latency 2x` (`fg_mode=0`, zero holdback for `30 -> 60` & `40 -> 80 FPS`):** Forward extrapolation (`N -> N+0.5`) combined with 120 Hz HDMI scanout (`8.3 ms`) and live **DualSense ATW** right-stick camera prediction (`-8` to `12.5 ms` camera turn latency). Real frames present immediately with **0 ms holdback**.
* **Mode 3 | `MOTION 2x` (`fg_mode=3`)** uses a five-sample depth cross and adjusts the blend toward the newer frame when colors disagree. A local filter limits yellow trails during Focus (L3 + R3). Enable **Enhanced HUD** to protect translucent overlays more aggressively. Some moving edges may then update at base FPS.
* **Mode 4 | `Smooth 3x` (`fg_mode=2`, `30 -> 90` & `40 -> 120 FPS` on 120 Hz):** Emits 2 bidirectional intermediate frames per real frame pair (`t = 0.333, 0.667`) using `buf[2]` (`t = 0.333`) and `buf[3]` (`t = 0.667`) with GPU-adaptive VRR pacing within the shared 64 MB FG allocation. Automatically falls back to Smooth 2x on 60 Hz TVs or whenever adaptive base frame times exceed `36 ms` (~28 FPS).
* **PS5 Reflex / Anti-Lag (`reflex=1`):** Syncs the CPU to Frame `N-1`'s GPU EOP fence right after submitting Frame `N`, capping the CPU render queue to 1 frame (`-15` to `-25 ms` input lag) with zero GPU bubble. Requires active Frame Generation (`fg=1`); most noticeable in GPU-bound scenarios (~99% GPU load, e.g. Low-Latency 2x).
* **Native PS5 GPU Post-Processing (`gfx1013`):** Requires active `fg=1`. Runs **uniformly on both real and generated frames in Smooth 2x** (zero sharpness/DoF flicker between frames; 0.000 ms GPU cost when OFF). Includes RIS-style **Motion-Aware RCAS Sharpening** (`fg_sharpness=0..100`, with noise floor, halo ceiling & motion-adaptive clarity) plus live **Depth-Based GPU Effects** (`fg_depth_fx=1` Foreground-Only RCAS — requires `fg_sharpness > 0`, `fg_depth_fx=2` Photo-Mode Background Bokeh DoF with live Focus Distance).
* **100% native on PS5 (64 MB RAM — incompatible with `base_highres=1` on Base PS5, which is automatically skipped when `fg=1` to prevent `CE-108255-1`):** Runs directly on `libSceAgcDriver` (`gfx1013` Oberon compute shader) in both HDR and SDR — no PC, capture card, external DLLs, or 1 GiB memory cuts needed.
* **VRR LFC (`lfc=1`):** Zero-artifact low-framerate compensation for 120 Hz VRR displays: the console repeats each real frame through its flip rate (no GPU cost, no 3rd buffer), keeping VRR smooth down to ~22 FPS. ViceTuner automatically detects your PS5's HDMI VRR state via `libSceRegMgr` and shows a live `VRR ON / OFF` badge in the Web UI.
* **DualSense In-Game Shortcuts (`L1 + R1` held, `L2`/`R2` released — toggleable live via **DualSense Shortcuts** / `shortcuts=1/0` in Web UI for phone cheat codes):**
  * **`L1 + R1 + D-Pad Up`:** Cycle **FrameGen Mode** (`Low-Latency 2x -> Smooth 2x -> MOTION 2x -> Smooth 3x` on 120 Hz, or `Low-Latency 2x -> Smooth 2x -> MOTION 2x` on 60 Hz) live.
  * **`L1 + R1 + D-Pad Down`:** Toggle **30 FPS Minigame Mode** (for frame-stepped `.ysc` minigames like safe cracking / hotwiring).
  * **`L1 + R1 + D-Pad Left / Right`:** Cycle through all **16 ReShade presets** live with a PS5 toast.
  * **`L1 + R1 + R3`:** Cycle **live Render Scale `%`** in 5% steps from `45%` up to your boot `res_pct` ceiling (requires `res_pct > 0` at launch) so you can compare sharpness vs FPS in real time.
* **Warmup & 120 Hz tip:** Allow ~15–20 seconds after loading into gameplay for FG pacing to lock in. On some 120 Hz monitors/TVs, disabling VRR in PS5 display settings (fixed 120 Hz) can further reduce panel overdrive ghosting.

## Community & Bug Reports

Have a bug to report, need help with settings, or want to share test results? Join the Discord server: https://discord.gg/Gv3dtgbc8.

## Known Issues

* **Expanded HUD (D-Pad Down)** leaves FG enabled. When GTA VI clears motion vectors, affected pixels reuse the real frame. Motion can look like base FPS until valid vectors return. Enhanced HUD cannot recover missing vectors.
* **`lod_lock=1` driving micro-stutter / rubberbanding:** Enabling `lod_lock=1` (Anti-Downgrade) can cause brief game-clock slowdowns or rubberbanding while driving fast as world streaming catches up. Keep `lod_lock=0` if you notice uneven driving motion.
* **Frame Generation color checks (#104, #105)** use the VideoOut buffer format at registration. If the format is unknown, FG stays inactive until supported buffers register. Test both SDR and HDR at 40 to 80 FPS during startup, expanded HUD, inventory, cutscenes and nitro. Record the display settings and the swap format in the log if colors change.
* **HDR mismatch (PS5 System vs GTA VI in-game):** Keep **HDR** matched between PS5 System Settings and GTA VI in-game settings (both ON or both OFF, or PS5 HDR set to *On When Supported*) when using Frame Generation to avoid viewport/camera placement issues or crashes on HDR↔SDR mismatch.
* **Frame Generation ghosting:** Some ghosting can still appear in both **Smooth** (`fg_mode=1`) and **Low-Latency** (`fg_mode=0`) modes — noticeably reduced in **Smooth** (mostly subtle around the character silhouette during camera pans), and more visible in **Low-Latency** due to single-frame forward extrapolation. Report any bugs via **GitHub Issues** or **Discord** and attach `/data/vicetuner/vicetuner.log`.

## Thermals & Temperatures

Unlocking the 30 FPS cap (especially combined with a lower `res_pct`) removes the idle time between frames, so the PS5 CPU/SoC runs at sustained full load—similar to native 60 FPS titles. Seeing **5–8 °C higher CPU temperatures** compared to stock 30 FPS is expected.

* The PS5's Zen 2 APU is rated up to ~100–105 °C `TjMax` with built-in hardware thermal protection.
* If your console reaches **~88–90 °C** (especially if it already runs at 80–83 °C at stock 30 FPS), check for **dust buildup, restricted airflow, or dry/shifted liquid metal** on older PS5 Fat units.
* **Recommended steps if temps are high:**
  * Adjust your fan curve / target temperature via **etaHEN / PS5 Fan Control**.
  * Ensure open ventilation and clean the heatsink/fan of dust.
  * Optionally raise `res_pct` (e.g. `55`–`60`) or lower `fps` to reduce sustained CPU load.

## Building from Source

### Docker (macOS / Linux / Windows)
```sh
chmod +x build.sh
./build.sh
```
The compiled `.elf` is written to `src/`.

### Local `ps5-payload-sdk`
```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
cd src
make
```

### GitHub Actions
Every code push automatically runs host unit tests and builds the payload via `.github/workflows/build.yml`; pushes to `main` also publish the `.elf` to **Releases** and update `repo.json`.

## Credits

* **[armanate](https://github.com/armanate/rdr2-60fps-runtime-patcher)** — runtime payload architecture, process/context verification, and DMAP page-table write logic.
* **[OverkillLabs3](https://github.com/OverkillLabs3)** — `pro_highres` PS5 Pro heap expansion, even render-resolution rounding (`compute_resolution`), resolution unit tests ([PR #16](https://github.com/HSgod/ViceTuner/pull/16)), and full mapping of all 108 `fwGraphicsSettings` / `fwAdvancedGraphicsSettings` offsets & runtime globals ([Issue #20](https://github.com/HSgod/ViceTuner/issues/20)).
* **[joshdurum](https://github.com/joshdurum)** — 60 Hz FrameGen VSync pacing, self-correcting VBlank phase-nudge, and photometric anti-ghosting guards ([PR #45](https://github.com/HSgod/ViceTuner/pull/45), [PR #52](https://github.com/HSgod/ViceTuner/pull/52)).
* **[AndrewsK30](https://github.com/AndrewsK30)** — Frame Generation buffer preservation across `sceVideoOutRegisterBuffers2` re-registrations and temporal motion validation anti-ghosting ([PR #55](https://github.com/HSgod/ViceTuner/pull/55), [PR #56](https://github.com/HSgod/ViceTuner/pull/56)).
* **[S01anum](https://github.com/S01anum)** — flip-rate VRR LFC (`lfc=1`) implementation and scheduler tests ([PR #69](https://github.com/HSgod/ViceTuner/pull/69)).
* **[Andrea17982](https://github.com/Andrea17982)** — Anti-Downgrade config persistence, Docker `build.sh` fix, and `.rodata`-based Sky & Side Darkening Fix ([PR #70](https://github.com/HSgod/ViceTuner/pull/70), [PR #71](https://github.com/HSgod/ViceTuner/pull/71), [PR #74](https://github.com/HSgod/ViceTuner/pull/74)).
* **[CaiMiao](https://github.com/CaiMiao)** — moving daemon `PID_PATH` to `/system_tmp` ([PR #63](https://github.com/HSgod/ViceTuner/pull/63)).
* **[TheaCriminal](https://github.com/TheaCriminal)** — additional `fwTimer` / region offsets referenced from the XML patch.
* **[Eizovoid](https://github.com/Eizovoid/gta-vi-ps5-patches)** — root-cause lead for the `CE-108255-1` close-game error (reimplemented here as a full `SPACECHECK00.dat` probe bypass).
* **[illusionyy](https://github.com/illusionyy/ps-patch-system)** — original HDMI 120 Hz output negotiation method (`sceVideoOutIsOutputSupported` / `sceVideoOutConfigureOutput` mode `15`), rewritten here as a fast direct-GOT hook with automatic 60 Hz fallback.
