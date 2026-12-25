# ViceTuner Configuration Guide (`config.txt`)

On first run, ViceTuner creates `/data/vicetuner/config.txt` with default settings *(existing `/data/gtavi-unlockfps/fps.txt` configs and legacy `fg_probe=` keys are migrated automatically)*. You can edit settings live via the **Web UI (`http://<PS5-IP>:6160`)** or over FTP without rebuilding; out-of-range values are clamped to safe defaults.

> **Not sure what to pick?** Use the **one-click presets** in the Web UI (**Quick** tab) or see **[SETTINGS.md](SETTINGS.md)** for ready-to-use **PS5 Fat/Slim** & **PS5 Pro** presets.

## Default `config.txt`

```ini
fps=60
res_pct=50
refresh_hz=auto
output_res=0
motion_blur=1
pro_highres=0
pro_rt_half=0
pro_taa2u=0
low_shadows=0
low_reflections=0
low_volumetric=0
lod_scale=0
low_bvh=0
base_highres=0
close_fix=0
weather_fix=0
fg=0
fg_mode=1
fg_sharpness=0
fg_depth_fx=0
fg_dof_focus=50
reflex=0
atw=1
lfc=0
shortcuts=1
preset=0
drs=0
lod_lock=0
sky_fix=0
quality_lock=0
no_vignette=0
no_grain=0
no_ca=0
no_lens_dist=0
```

---

## 1. Framerate, Display & Frame Generation

| Option | Values | Default | What it does |
| --- | --- | --- | --- |
| **`fps`** | `30` / `40` / `60` | `60` | Target framerate cap (`[LIVE]` in Web UI). On a **60 Hz** TV: `30` locks to 30 FPS (or `30 -> 60` with `fg=1`), `60` unlocks up to 60 FPS. On a **120 Hz** TV (`refresh_hz=auto`/`120`), `40` locks to an even 40.00 FPS (`120 / 3`). |
| **`res_pct`** | `0`, or `25`–`100` | `50` | Internal rendering resolution (% of output). `50` = 1080p at 4K output (default), `0` = game stock. |
| **`refresh_hz`** | `auto` / `60` / `120` | `auto` | Built-in HDMI 120 Hz negotiation (no `ps-patch-system` needed). **`auto`** and **`120`** enable 120 Hz when supported and fall back to 60 Hz on 60 Hz TVs (load payload **before** launching GTAVI); **`60`** keeps stock 60 Hz. |
| **`output_res`** | `0` / `1440` / `1080` | `0` | *(Experimental)* Changes output resolution (`0` = 4K, `1440` = 1440p, `1080` = 1080p) instead of upscaling to 4K. Keep PS5 System HDR and in-game HDR matched (or PS5 HDR set to *On When Supported*) when using `1080` on a 4K TV to avoid a 1/4-screen viewport crop. |
| **`motion_blur`** | `0` / `1` | `1` | `[LIVE]` `1` = stock; `0` = disables motion blur for sharper motion (recommended with `fg=1` or `res_pct=50`). |
| **`fg`** | `0` / `1` | `0` | `1` = native PS5 GPU **Frame Generation** (64 MB RAM, auto HDR & SDR) for `30 -> 60`, `30 -> 90`, `40 -> 80`, or `40 -> 120 FPS`. **Must be enabled (`fg=1`) before launching GTAVI** so ViceTuner can reserve 64 MB from the Main Pool and register the 3rd and 4th swapchain buffers (`buf[2]` & `buf[3]`) at boot; once launched with `fg=1`, pausing/resuming FG and switching modes apply live in Web UI (**Quick** / **Tuning -> Frame Generation & Post-FX**). |
| **`fg_mode`** | `0` / `1` / `2` / `3` | `1` | `[LIVE]` Frame Generation mode: `1` = **Smooth 2x** *(default, bidirectional `N-1 <-> N`, cleanest for `30 -> 60` & `40 -> 80 FPS`)*; `0` = **Low-Latency 2x** *(forward `N+0.5` + DualSense ATW, 0 ms holdback)*; `3` = **MOTION 2x** (five depth samples and adaptive blending), `2` = **Smooth 3x** *(`30 -> 90` & `40 -> 120 FPS` on 120 Hz, auto-falls back to 2x on 60 Hz or when adaptive base frame times exceed `36 ms`)*. |
| **`fg_enhanced_hud`** | `0` / `1` | `0` | `[LIVE]` Protect translucent HUD pixels in MOTION 2x only. |
| **`fg_sharpness`** | `0`–`100` | `0` | `[LIVE]` Requires active `fg=1`. Native PS5 Oberon (`gfx1013`) RIS-style **Motion-Aware RCAS Sharpening** (`0` = OFF, `35`–`50` recommended to counter bilinear softness at `res_pct=50`). Runs uniformly on both real and generated frames in Smooth 2x (zero flicker between frames; 0 ms cost when OFF). |
| **`fg_depth_fx`** | `0` / `1` / `2` | `0` | `[LIVE]` Requires active `fg=1`. Depth-Based PS5 GPU Effects using GTA VI's live `R32_FLOAT` reversed-Z depth buffer: `0` = OFF, `1` = **Foreground-Only RCAS** *(requires `fg_sharpness > 0`; sharpens character/vehicles without distant sky/foliage shimmer — note: high `fg_sharpness` `50+` with `fg_depth_fx=1` can accentuate character silhouette edges during pans; use `20`–`35` or `fg_depth_fx=0` for the cleanest outline)*, `2` = **Depth DoF** *(cinematic photo-mode background bokeh)*. |
| **`fg_dof_focus`** | `0`–`100` | `50` | `[LIVE]` Reversed-Z focal plane distance for `fg_depth_fx=2` (`20` = Very Near close-up, `50` = Balanced, `80` = Far). |
| **`reflex`** | `0` / `1` | `0` | `[LIVE]` Requires active `fg=1`. **PS5 Reflex / Anti-Lag**: caps the CPU render queue to 1 frame via GTA VI's GPU EOP fence (`-15` to `-25 ms` input lag with zero GPU bubble; most effective when GPU-bound ~99%, e.g. Low-Latency 2x). |
| **`atw`** | `0` / `1` | `1` | `[LIVE]` DualSense right-stick Depth-Aware Asynchronous Timewarp (ATW) on generated frames (`-8` to `12.5 ms` camera turn latency). |
| **`lfc`** | `0` / `1` | `0` | `[LIVE]` **VRR LFC** for 120 Hz VRR displays (`refresh_hz=auto` / `120`): repeats real frames via flip rate so VRR stays smooth down to ~22 FPS (zero artifacts, no GPU cost or extra RAM). Automatically guarded by live PS5 HDMI VRR detection (`libSceRegMgr`) and inactive while FrameGen (`fg=1`) is running. (`fg=2` from a v2.0.0 config is read as `lfc=1`.) |
| **`shortcuts`** | `0` / `1` | `1` | `[LIVE]` Enables or disables all DualSense `L1 + R1` in-game shortcuts (`D-Pad` + `R3`; `0` = OFF, recommended when entering phone cheat codes). |

### `res_pct` Reference Values (4K Output)

> **Memory limit:** With default settings, going above **`67%`** on base PS5 or **`66%`** on PS5 Pro crashes on startup due to the game's built-in memory limit. To go higher, enable **`pro_highres=1`** (PS5 Pro, 4K output) or **`base_highres=1`** *(experimental, base PS5)* and load the payload **before** starting GTAVI.

| `res_pct` | Internal Res (at 4K `output_res=0`) | Notes |
| --- | --- | --- |
| `70`–`100` | `2688x1512` – `3840x2160` | Requires **`pro_highres=1`** on PS5 Pro (4K output). `<=90%` tested clean; `100%` leaves minimal main pool headroom (OOM risk in heavy scenes). |
| `67` | `2560x1440` | **Stock PS5 Fat/Slim** (`TAA2U`). Crashes on **PS5 Pro** without `pro_highres=1` (use `0` for stock PS5 Pro `2560x1440`). |
| `55`–`60` | `2112x1188` – `2304x1296` | Sharper image (`66%` is the upper limit on **PS5 Pro** without `pro_highres`). |
| **`50`** | **`1920x1080`** | **Default** — ~44% fewer pixels than base PS5 stock, keeps graphics settings stock. |

---

## 2. PS5 Pro Options

| Option | Values | Default | What it does |
| --- | --- | --- | --- |
| **`pro_highres`** | `0` / `1` | `0` | *(PS5 Pro, 4K output)* Expands PS5 Pro video memory at startup so `res_pct` above `66` (up to `90%` recommended; `100%` carries OOM risk) runs with full RT without crashing. |
| **`pro_rt_half`** | `0` / `1` | `0` | *(Experimental, PS5 Pro)* Lowers PS5 Pro's RT / GI quality tier to base PS5 level across all 4 readers for higher FPS while keeping PSSR and normal ocean water. |
| **`pro_taa2u`** | `0` / `1` | `0` | *(Experimental, PS5 Pro)* Uses standard TAA2U instead of PSSR on PS5 Pro (can improve GPU FPS or reduce foliage shimmering). |

---

## 3. Performance & Graphics Tweaks *(Experimental)*

All options below default to **`0`** and require loading the payload **before** starting GTAVI:

| Option | Values | Default | What it does |
| --- | --- | --- | --- |
| **`low_shadows`** | `0`–`3` | `0` | `1` = directional shadow map `1280`; `2` = + fast soft-shadow filter (`12` -> `2`); `3` = + disables dynamic & LOD RT shadows (keeps ocean water & GI intact). |
| **`low_reflections`** | `0` / `1` | `0` | Lowers environment reflection map resolution from `256` to `128` (4x fewer pixels). |
| **`low_volumetric`** | `0` / `1` | `0` | Lowers volumetric clouds and fog quality (raymarch + lighting) for extra GPU FPS. |
| **`lod_scale`** | `0`, or `50`–`100` | `0` | Draw distance % (`0` = stock `100%`). Cuts **CPU and GPU** load in dense city scenes. |
| **`low_bvh`** | `0` / `1` | `0` | Lowers RT BVH geometry tree quality to cut **CPU and GPU** RT overhead. |
| **`base_highres`** | `0` / `1` | `0` | *(Base PS5, incompatible with `fg=1`)* Expands base PS5 video memory at startup for higher `res_pct` without FrameGen (e.g. `output_res=1440` + `res_pct=75-80`; `75` is sweet spot, `80` dips below 30 FPS, `90-100` crashes). Automatically skipped when `fg=1` is active to prevent `CE-108255-1`. |

---

## 4. Stability, Weather & Web UI

| Option | Values | Default | What it does |
| --- | --- | --- | --- |
| **`close_fix`** | `0` / `1` | `0` | Opt-in CE-108255-1 close-game crash fix for older `01.000–01.002` builds (automatically skipped on `01.003+`, which fixed it natively). |
| **`weather_fix`** | `0` / `1` | `0` | `[LIVE]` **Dynamic Weather (All 181 Cycles)**: unlocks all 181 random weather cycles without story lock (zero code cave, works on `01.000–01.003.001`, reversible live). |
| **`preset`** | `0`–`15` | `0` | Startup Timecycle ReShade preset (`0` = Stock, `1`–`15` = ViceTuner visual profiles). |
| **`drs`** | `0` / `30` / `40` / `60` | `0` | `[LIVE]` Dynamic Resolution Scaling (`TAA2U` & `PSSR`) — smoothly lowers internal render `%` within the boot VRAM ceiling (down to `45%`) to hold the target FPS (clamped to `<= fps`); requires `res_pct > 0`. Note: while DRS actively scales below boot `res_pct`, planar mirror reflections may temporarily appear offset or dark until resolution scales back up. |
| **`lod_lock`** | `0` / `1` | `0` | `[LIVE]` Anti-Downgrade: prevents dynamic LOD distance drops during fast movement. **Trade-off:** less pop-in, but when driving fast the game may briefly slow its clock while streaming catches up (the car and the world slow down for ~1–2 s). Measured on a PS5 Pro, 13.60, 01.002.001: with the `lod_mult` values at `1.0`, the game's time step dropped to ~1.2 ms for ~2 s while frames stayed at 40/s; with the stock LOD on the same roads it did not happen. See [Anti-Downgrade field notes](#anti-downgrade-field-notes-ps5-pro-1360). |
| **`sky_fix`** | `0` / `1` | `0` | `[LIVE]` Anti-Downgrade: prevents sky/cloud quality downgrades in heavy scenes. |
| **`quality_lock`** | `0` / `1` | `0` | `[LIVE]` Anti-Downgrade: locks Action-Mode quality budget so the engine doesn't scale down effects. Also removes the ~1 m² "square" of different shadow around the player that appears when the game lowers the sun shadow quality or drops the local shadow cascades (seen on a PS5 Pro; cost was 0–2 late frames per 30 s at a 40 FPS lock). |
| **`no_vignette`** | `0` / `1` | `0` | `[LIVE]` ReShade PostFX: disables dark vignette around screen edges. |
| **`no_grain`** | `0` / `1` | `0` | `[LIVE]` ReShade PostFX: disables film grain noise. |
| **`no_ca`** | `0` / `1` | `0` | `[LIVE]` ReShade PostFX: disables chromatic aberration RGB edge fringing. |
| **`no_lens_dist`** | `0` / `1` | `0` | `[LIVE]` ReShade PostFX: disables subtle fish-eye edge lens distortion (great with high Camera FOV). |
| **`web_port`** | `1024`–`65535` | `6160` | TCP port for the built-in ViceTuner Web UI (`http://<PS5-IP>:<web_port>`). |

> **DualSense In-Game Shortcuts (`L1 + R1` held, `L2`/`R2` released):** Works across FrameGen, VRR LFC, and native modes (60 Hz & 120 Hz) without opening the Web UI (toggleable live via **DualSense Shortcuts** / `shortcuts=0` in **Tuning -> Graphics, Memory & Extras** when entering phone cheat codes):
> * **`L1 + R1 + D-Pad Up`:** Cycle **FrameGen Mode** (`Low-Latency 2x -> Smooth 2x -> MOTION 2x -> Smooth 3x` on 120 Hz, or `Low-Latency 2x -> Smooth 2x -> MOTION 2x` on 60 Hz) live.
> * **`L1 + R1 + D-Pad Down`:** Toggle **Minigame Mode (30 FPS)** on/off.
> * **`L1 + R1 + D-Pad Left / Right`:** Cycle all **16 ReShade presets** live.
> * **`L1 + R1 + R3`:** Cycle **live Render Scale `%`** in 5% steps from `45%` up to your boot `res_pct` ceiling (requires `res_pct > 0` at launch).

### Anti-Downgrade field notes (PS5 Pro, 13.60)

Measured on one PS5 Pro, firmware 13.60, GTA VI 01.002.001, at a 40 FPS lock on a 120 Hz TV, without frame generation. The values were written live into the game's timecycle render arrays (the same values the LOD Lock and Quality Lock sites make the game read). This was not done with a ViceTuner build, but the effect on the game should be the same.

* **What the game cuts on its own while you play:** `lod_mult` (`0x533`) moves between `0.7` and `1.0`, terrain HD (`0x53b`) between `0.3` and `0.5`, grass (`0x545`) between `0.7` and `1.0`, and far environment (`0x54b`) stays at `0.5`. The sun shadow low-resolution blend (`0xc6`) moves between `0.0` and `1.0`, and the local shadow cascades (`0xff`) drop from `2` to `0`, for example when driving fast. The index names were checked against the game's own timecycle name table (joaat).
* **Quality Lock** (`0xc4` = 0, `0xc6` = 0, `0xff` = 2, `0x10f..0x111` = 1.0): the "square" of different shadow around the player went away. The cost was small: 0–2 late frames per 30 s, only in city CPU hitches.
* **LOD Lock** (`lod_mult` values at `1.0`): there was less pop-in, but the player felt short moments while driving fast where "the car brakes and everything slows down". The game's timer block (`0xe76ac80`: +0 game ms, +4 frames, +0xC time step, +0x14 fps) was sampled 50 times a second. With LOD at `1.0`, one event in 120 s: the time step fell to ~1.2 ms for ~2 s while frames kept coming at 40/s, so game time ran at ~5 %. With the stock LOD on the same roads there were none in 180 s. A late frame alone does not do this, because the time step follows real time. It looks like the game slows its clock when streaming cannot keep up.

---

Logs are saved to `/data/vicetuner/vicetuner.log`. See **[SETTINGS.md](SETTINGS.md)** for ready-to-use presets.
