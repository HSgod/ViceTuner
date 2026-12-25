# Recommended Settings (`config.txt` / Web UI)

All presets below are available as **one-click buttons** in the **ViceTuner Web UI** (`http://<PS5-IP>:6160` → **Quick** tab), or you can copy any preset into `/data/vicetuner/config.txt` over FTP *(legacy `/data/gtavi-unlockfps/fps.txt` configs are migrated automatically on first run; see **[SETUP.md](SETUP.md)** for the full option list)*. ViceTuner stays resident in the background, so changes take effect automatically the next time you restart GTAVI without resending the payload.

> **Memory limit for high `res_pct`:** With default settings, going above **`67%`** on base PS5 Fat/Slim or **`66%`** on PS5 Pro will crash the game on startup due to its built-in memory limit (even with `output_res=1440` or `1080`). To go higher (e.g. `70`–`100`), enable **`pro_highres=1`** (PS5 Pro, 4K output — see preset 4) or **`base_highres=1`** *(experimental, base PS5)* and load the payload **before** starting the game.

---

## PS5 Fat / Slim

### 1. Smooth 80 FPS via Frame Generation (`40 → 80 FPS`, 120 Hz VRR) *(Best FG)*
```ini
fps=40
res_pct=50
lod_scale=80
refresh_hz=auto
output_res=0
motion_blur=0
low_shadows=1
low_reflections=1
low_volumetric=1
fg=1
fg_mode=1
```
* **Best FrameGen experience on base PS5 (120 Hz VRR):** locks a rock-solid **`40.00 FPS`** base (`25.0 ms`) at **`1920×1080` → `TAA2U` 4K** and doubles output to **`80 FPS`**. Uses **Smooth 2x (`fg_mode=1`, default)** for the cleanest image with minimal ghosting; switch live in the Web UI (or via `L1 + R1 + D-Pad Up`) to **Low-Latency 2x (`fg_mode=0`)** for 0 ms holdback + DualSense ATW, or **Smooth 3x (`fg_mode=2`)** for `40 → 120` / `30 → 90 FPS` on 120 Hz. Optional live add-ons: **`reflex=1`** (PS5 Reflex / Anti-Lag) and **`fg_sharpness=35`** (native PS5 GPU RCAS sharpening). *(Enable `fg=1` before launching GTAVI to reserve the 64 MB buffer.)*
* Light visual cuts (`low_shadows=1`, `low_reflections=1`, `low_volumetric=1`, `lod_scale=80`) keep GPU headroom free so dense city scenes don't drop below 40 FPS or starve the FG shader.

### 2. Smooth 60 FPS via Frame Generation (`30 → 60 FPS`, 60 Hz TVs)
```ini
fps=30
res_pct=50
lod_scale=80
refresh_hz=auto
output_res=0
motion_blur=0
low_shadows=1
low_reflections=1
low_volumetric=1
fg=1
fg_mode=1
```
* **For 60 Hz displays without 120 Hz/VRR:** locks **`30 FPS`** base (`33.3 ms`) at **`1920×1080` → `TAA2U` 4K** and doubles to **`60 FPS`** using **Smooth (`fg_mode=1`, bidirectional `N-1 ↔ N`)** for the cleanest image and minimal ghosting. *(You can also switch to `fg_mode=0` live in the Web UI, though Low-Latency shows more ghosting at 30 FPS due to longer 33 ms motion vectors.)*

### 3. Locked 40 FPS on 120 Hz Displays *(Recommended — Native, No FG)*
```ini
fps=40
res_pct=55
refresh_hz=auto
output_res=0
motion_blur=0
```
* **Built-in 120 Hz output** — no external `ps-patch-system` needed (enable **120 Hz Output → Automatic** in PS5 Settings, remove any old `ps-patch-system` 120 Hz patch, and load the payload **before** starting GTAVI; automatically falls back to 60 Hz on 60 Hz TVs).
* Locks hardware V-Sync to an even **`40.00 FPS`** (`120 / 3`) at **`2112×1188` → `TAA2U` 4K** with native responsiveness and zero Frame Generation artifacts. Use `res_pct=50` (or add `low_shadows=1` / `low_volumetric=1`) for extra headroom in dense city scenes.

### 4. Unlocked 60 FPS (4K VRR 48–60 Hz)
```ini
fps=60
res_pct=50
refresh_hz=60
output_res=0
motion_blur=0
```
* Renders internally at **`1920×1080`** and upscales to 4K via `TAA2U` (~44–55+ FPS, best paired with PS5 VRR 48–60 Hz).
* Add `low_shadows=2`, `low_volumetric=1`, or `lod_scale=80` to keep lows inside the 48+ Hz VRR window.

---

## PS5 Pro

### 1. Smooth 80 FPS via Frame Generation (`40 → 80 FPS`, PSSR, 120 Hz VRR) *(Best FG)*
```ini
fps=40
res_pct=60
refresh_hz=auto
output_res=0
motion_blur=0
fg=1
fg_mode=1
```
* Locks a rock-solid **`40.00 FPS`** base at **`2304×1296` → PSSR 4K** and doubles output to **`80 FPS`** natively on the GPU (`fg=1`, enable before launching GTAVI). Uses **Smooth 2x (`fg_mode=1`, default)** for the cleanest image; switch live (Web UI or `L1 + R1 + D-Pad Up`) to **Low-Latency 2x (`fg_mode=0`)** or **Smooth 3x (`fg_mode=2`, `40 → 120` / `30 → 90 FPS` on 120 Hz)**, and optionally enable **`reflex=1`** / **`fg_sharpness=35`**. On **60 Hz TVs**, set `fps=30` and `fg_mode=1` (`30 → 60` Smooth).

### 2. Locked 40 FPS on 120 Hz Displays *(Recommended — Native, No FG)*
```ini
fps=40
res_pct=60
refresh_hz=auto
output_res=0
motion_blur=0
```
* **Built-in 120 Hz output** (`refresh_hz=auto`, load payload **before** starting GTAVI). Locks hardware V-Sync to an even **`40.00 FPS`** (`120 / 3`) at **`2304×1296` → PSSR 4K**.

### 3. Unlocked 60 FPS (4K VRR)
```ini
fps=60
res_pct=55
refresh_hz=60
output_res=0
pro_rt_half=0
```
* Renders internally at **`2112×1188`** and upscales to 4K via native **PSSR** (~50–60 FPS).
* For maximum native FPS (~55–60 FPS inside VRR), set `res_pct=50` and `pro_rt_half=1` (lowers RT reflections to half-res while keeping PSSR and intact ocean water).

### 4. Above-Stock Resolution with Full RT *(Experimental)*
```ini
fps=40
res_pct=80
refresh_hz=auto
output_res=0
pro_rt_half=0
pro_highres=1
```
* **`3072×1728` → PSSR 4K** with full-res RT. `fps=40` uses built-in 120 Hz on 120 Hz displays; on 60 Hz TVs use `fps=30`, `refresh_hz=60`.
* `pro_highres=1` enlarges the render heaps that cause the `67%+` crash (`0x08930da7`) and takes the memory from the main pool. Load the payload **before** starting GTAVI, or it falls back to `2532×1424`.
* Up to `res_pct=90` tested clean (`<=90%` recommended). `85%+` dips below 30 FPS; `100%` leaves minimal main pool headroom and risks out-of-memory crashes in heavy scenes.

---

## 120 Hz, Frame Generation & VRR Note

* **Built-in 120 Hz (`refresh_hz=auto`, default):** No external `ps-patch-system` is required (remove any previous `ps-patch-system` 120 Hz patch for GTAVI to avoid conflicts). Make sure **120 Hz Output → Automatic** is enabled in PS5 Settings and load the payload **before** starting GTAVI. On 60 Hz displays, `refresh_hz=auto` automatically falls back to 60 Hz without applying 120 Hz dividers.
* **Frame Generation (`fg=1`) on 120 Hz (HDR & SDR):** Works cleanly in both HDR and SDR. Using `fps=40` + `fg=1` with `refresh_hz=auto` on a 120 Hz display cuts scanout latency (~8 ms faster than 60 Hz) and delivers the cleanest `40 -> 80` motion. On some 120 Hz monitors/TVs, **disabling VRR** in PS5 display settings (fixed 120 Hz) noticeably reduces panel overdrive ghosting. Allow **~15–20 seconds** after loading into gameplay for FG pacing to lock in.
* **Match PS5 System HDR & In-Game HDR:** Keep **PS5 System HDR** and **GTAVI in-game HDR** matched (both ON, both OFF, or set PS5 HDR to **On When Supported**). Mixing PS5 HDR *Always On* with GTAVI HDR *OFF* can cause a 1/4-screen crop when using `output_res=1080` on a 4K display, and avoid toggling HDR live mid-game with `fg=1`.
* **Locked 40 FPS (`fps=40`, `refresh_hz=auto`) does not require VRR:** On a 120 Hz signal, GTAVI uses a hardware `120 / 3` divider (`25.0 ms` per frame — identical to official PS5 40 FPS Fidelity modes).
* **PS5 VRR range is `48–120 Hz` (built-in VRR LFC via `lfc=1`):** GTAVI has no native LFC, so ViceTuner includes **`lfc=1` (VRR LFC)** — the console repeats each real frame as often as the frame time needs (flip rate; zero FG artifacts, no 3rd buffer) on 120 Hz VRR displays (`refresh_hz=auto`, `fps=60`, `lfc=1`), keeping VRR smooth down to ~22 FPS. Without `lfc=1`, tune settings (`res_pct=50` + optional `low_shadows`, `low_volumetric`, `lod_scale`, `drs=60`, or `pro_rt_half=1` on PS5 Pro) to stay above **~34 FPS**, where unlocked `fps=60` starts to judder.

---

## Approximate FPS Benchmarks

FPS varies heavily by location (indoors / beach vs dense city driving). Typical ranges reported by the community:

| Console | Settings Summary | Typical FPS | Notes |
| --- | --- | --- | --- |
| **PS5 Fat / Slim** | `fps=30`, `res_pct=50`, `lod=80`, `shad=1, refl=1, vol=1`, `fg=1` | **Locked 60 (FG)** | Most stable 60 FPS on base PS5 (`refresh_hz=auto` recommended). |
| **PS5 Fat / Slim** | `fps=40`, `res_pct=50`, `lod=80`, `shad=1, refl=1, vol=1`, `fg=1` | **Locked 80 (FG)** | Best FG feel on 120 Hz VRR displays (shorter vectors & lower lag). |
| **PS5 Fat / Slim** | `fps=40`, `res_pct=50`–`55`, `refresh_hz=auto` | **Locked 40** | Built-in 120 Hz, native responsiveness without FG. |
| **PS5 Fat / Slim** | `fps=60`, `res_pct=50`, `output_res=0` | **~44–55+** | Unlocked VRR mode; add `low_shadows=2`, `low_volumetric=1`, `lod_scale=80` for higher lows. |
| **PS5 Pro** | `fps=30`, `res_pct=60`, `fg=1`, `refresh_hz=auto` | **Locked 60 (FG)** | High-res PSSR 4K doubled to 60 FPS. |
| **PS5 Pro** | `fps=40`, `res_pct=60`–`80`, `refresh_hz=auto`, `pro_highres=1` | **Locked 40** | Sharpest playable native mode with full RT (`85%+` dips below 30 FPS). |
| **PS5 Pro** | `fps=60`, `res_pct=50`–`55`, `pro_rt_half=0/1` | **~41–60** | Native 60 FPS VRR (CPU-bound in dense city areas; `pro_rt_half=1` helps GPU-bound scenes, while `lod_scale=80` / `low_bvh=1` help city lows). |

---

## Combining `output_res` with `res_pct`

`res_pct` always scales relative to **`output_res`**. With default settings, keep `res_pct` at **`0` or `<= 67`** on base PS5 and **`0` or `<= 66`** on PS5 Pro (higher values require `pro_highres=1` on PS5 Pro at 4K, or experimental `base_highres=1` on base PS5):

| `output_res` | `res_pct` | Effective Internal → Output | Notes |
| --- | --- | --- | --- |
| `0` *(4K)* | `50` | `1920×1080` → `3840×2160` | **Default** — best balance on 4K TVs. |
| `0` *(4K)* | `55` / `60` | `2112×1188` / `2304×1296` → `3840×2160` | Sharper 4K output (works on PS5 & PS5 Pro). |
| `1440` | `0` *(stock)* | `1706×960` (PS5) / `1493×840` (Pro) → `2560×1440` | Native 1440p output without 4K upscaling/post-FX. |
| `1440` | `60` | `1536×864` → `2560×1440` | Confirmed working on PS5 Pro (`67%+` crashes with default memory). |
| `1440` | `75` *(with `base_highres=1`)* | `1920×1080` → `2560×1440` | Confirmed working on base PS5 (`80` also boots but dips below 30 FPS). |
| `1080` | `0` *(stock)* | `1280×720` → `1920×1080` | Native 1080p output (lightest GPU load). |

---

## Experimental Performance & Visual Tweaks

All tweaks below can be combined with any preset above (load the payload **before** starting GTAVI; see **[SETUP.md](SETUP.md)** for full details):

* **`fg=1`** *(Enable before launch)* — enables native PS5 Frame Generation (must be enabled before launching GTAVI so ViceTuner can reserve 64 MB from the Main Pool and register the 3rd and 4th swapchain buffers (`buf[2]` & `buf[3]`) at boot; once launched with `fg=1`, pausing/resuming FG works live).
* **`fg_mode=1` / `0` / `2` / `3`** *(Live, default `1` = Smooth 2x)* — selects the Frame Generation engine live in Web UI (**Quick** / **Tuning -> Frame Generation & Post-FX** or `L1 + R1 + D-Pad Up`): `1` = **Smooth 2x** (default: bidirectional `N-1 ↔ N`, cleanest image and minimal ghosting for `30 → 60` and `40 → 80`); `0` = **Low-Latency 2x** (forward `N+0.5` + DualSense ATW, 0 ms holdback, lowest input lag for `30 → 60` & `40 → 80`); `3` = **MOTION 2x** (five depth samples and adaptive blending), `2` = **Smooth 3x** (`30 → 90` & `40 → 120 FPS` on 120 Hz using `buf[2]` & `buf[3]`).
* **Enhanced HUD** (`fg_enhanced_hud=1`, off by default) increases protection for translucent overlays in MOTION 2x. It has no effect in other modes.
* **`L1 + R1` DualSense Shortcuts** *(Live, toggleable via `shortcuts=1/0`)* — `D-Pad Up` cycles FrameGen modes (skips Smooth 3x on 60 Hz TVs), `D-Pad Down` toggles **Minigame Mode (30 FPS)**, `D-Pad Left/Right` cycles all 16 ReShade presets, and **`R3`** cycles live **Render Scale `%`** (`45%` up to boot `res_pct` ceiling, requires `res_pct > 0`). Requires `L2`/`R2` released; disable **DualSense Shortcuts** in Web UI (`shortcuts=0`) to disable all shortcuts (e.g. when using phone cheat codes).
* **`atw=1`** *(Live, default ON)* — enables DualSense right-stick Asynchronous Timewarp (ATW) camera prediction on generated frames (`-8` to `12.5 ms` camera turn latency). Can be toggled live in the Web UI (**Tuning -> Frame Generation & Post-FX**) without restarting the game.
* **`no_lens_dist=1`** *(Live, default OFF)* — disables subtle edge lens distortion ("fish-eye" warp), especially helpful when paired with higher Camera FOV values. Saved in `/data/vicetuner/config.txt` alongside all live Visuals sliders (`sl_saturation`, `sl_exposure`, `sl_color_temp`, `sl_bloom`).
* **`skip_intro=1`** skips the Rockstar logo movie on the next launch (off by default; Full mode / FSELF only). Start ViceTuner before GTA VI, enable **Tuning → Graphics, Memory & Extras → Skip Intro** and select **Save Settings**. The patch checks both locations before writing and skips incompatible builds. Enable this option in only one tool. Credits go to [ZiZc3 and the VI-Patch contributors](https://github.com/ZiZc3/VI-Patch) and lowbit’s Leonida Enhanced Edition for the [01.002.001](https://github.com/lowbit/leonida-enhanced-edition/blob/v1.2.0/src/patches.h) and [01.003.001](https://github.com/lowbit/leonida-enhanced-edition/blob/976b9915153f99ae9a4af93de77a1ff14d44ecd1/src/patches.h) patch data.
* **`motion_blur=0`** *(PS5 & PS5 Pro)* — disables motion blur for a noticeably sharper image in motion at `res_pct=50`–`55` + small GPU savings (recommended with `fg=1`).
* **`pro_taa2u=1`** *(PS5 Pro)* — uses standard TAA2U upscaling instead of PSSR on PS5 Pro (can improve GPU FPS or reduce shimmering on trees/foliage).
* **`low_shadows=1` / `2` / `3`** *(PS5 & PS5 Pro)* — `1` lowers directional shadow map to `1280`; `2` also lowers soft-shadow filtering (`12` → `2`); `3` also disables dynamic & LOD ray-traced shadows for maximum GPU savings.
* **`low_reflections=1`** *(PS5 & PS5 Pro)* — lowers environment reflection map resolution (`256` → `128`).
* **`low_volumetric=1`** *(PS5 & PS5 Pro)* — lowers volumetric clouds & fog quality (raymarch + lighting) for extra GPU FPS.
* **`lod_scale=75`** *(PS5 & PS5 Pro, `50`–`100`%)* — lowers draw distance to reduce **both CPU and GPU** load in dense city areas.
* **`low_bvh=1`** *(PS5 & PS5 Pro)* — lowers the ray-tracing BVH geometry tree quality to reduce **CPU and GPU** RT overhead.
* **`base_highres=1`** *(Base PS5, incompatible with `fg=1`)* — expands base PS5 video memory at startup so you can run higher `res_pct` ratios without Frame Generation (e.g. `output_res=1440` + `res_pct=75–80`; `75` is recommended, `80` dips below 30 FPS, `90–100` crashes). Cannot be combined with `fg=1` on Base PS5 due to Main Pool memory limits (automatically skipped if `fg=1` is enabled to prevent `CE-108255-1`).
