# logical-lock

A native, GPU-accelerated **Material 3 Expressive** lockscreen for Fedora and Hyprland, written in C++ as part of the `logical-*` desktop environment.

## Highlights

- **Zero heavy toolkits** — No GTK, Qt, Electron, or QML. Built directly on `wayland-client`, `wayland-egl`, OpenGL ES 3.0, Cairo, and `libpam`.
- **Minimal protocol footprint** — Uses `ext-session-lock-v1` directly with proper multi-output handling and off-thread PAM authentication.
- **GPU-accelerated blur & SDF UI** — Smooth multi-pass Dual-Kawase wallpaper blur and razor-sharp Signed Distance Field (SDF) fragment shaders running at full refresh rate.
- **Zero-cost idle** — Driven by Wayland `frame` callbacks and `CLOCK_MONOTONIC`; stops requesting frames completely once animations settle (0% idle CPU/GPU wakeups).
- **Material 3 Expressive design** — Dynamic `matugen` color harmony, bold variable-font clock presets, tactile spring physics, and Android-inspired shape-morphing password feedback.

## Features

### Expressive Clock Layouts

Switchable directly from `logical-settings`:

- **Stacked Bold** — Oversized two-line `HH / MM` centered over the wallpaper.
- **Compact Side** — Horizontal `HH:MM` paired with the date and status line.
- **Tall Condensed** — Narrow, high-contrast display numerals.

Supports variable font axes (`wght`, `wdth`, `ROND`, optical size) when available. Text is rasterized offscreen via Cairo into cached RGBA textures and re-uploaded only when content or font settings change.

### Shape-Morphing Password Input

Typing wakes a pill-shaped container (`surface_container_high`) with spring-driven width expansion. Each character spawns a crisp SDF silhouette that morphs smoothly between Material 3 Expressive shapes (circle, soft burst, scallop, clover, pill, arch, flower, tilted square) with subtle rotation and bounce.

- **Backspace:** Smooth shrink/morph out.
- **Verifying:** Non-blocking wave animation while PAM runs on a worker thread.
- **Error:** Horizontal spring shake, `error` border flash, and instant buffer wipe.
- **Idle / `Escape`:** Collapses cleanly back to the clock view.

### Status Row

Compact indicator showing the active `xkb` keyboard layout, Caps Lock state, and battery level (when `/sys/class/power_supply` is present).

### Security

- Covers all `wl_output`s immediately on lock before entering the animation.
- Exclusive keyboard grab while locked.
- Properly handles `ext_session_lock_v1.locked` and `finished`.
- Passwords are never logged and are wiped immediately with `explicit_bzero`.

## Architecture

| Layer        | Technology                               | Purpose                                 |
| ------------ | ---------------------------------------- | --------------------------------------- |
| Session lock | `wayland-client` + `ext-session-lock-v1` | Native Wayland locking & input grab     |
| Auth         | `libpam` (worker thread)                 | Non-blocking password verification      |
| Rendering    | `wayland-egl` + OpenGL ES 3.0            | Dual-Kawase blur & SDF shape morphing   |
| Text         | Cairo (cached RGBA GL textures)          | Crisp clock, date, and status rendering |
| Motion       | Damped harmonic oscillator               | M3 Expressive spatial & effects springs |

## Motion & Transitions

- **Lock:** Instant opaque cover followed by animated blur/scrim ramp and spring-settled clock/UI (`scale`, `translateY`).
- **Typing:** Spring pill expansion and per-character shape morphing.
- **Unlock:** Subtle wallpaper zoom (`1.0 -> 1.04`), blur/scrim dissolve, and clock/pill fade-out before calling `unlock_and_destroy()`.

## Configuration

`logical-lock` reads live settings and Material You colors from the shared `logical-*` config and integrates with **`logical-settings`** under **Lockscreen**:

- **Clock layout:** `Expressive Dial` (default), `Stacked Bold`, `Compact Side`, `Tall Condensed`
- **Clock font:** Family picker, size, weight, and variable font axes
- **Clock color role:** `primary`, `on_surface`, `secondary`, `tertiary`
- **Background:** Subtle wallpaper blur and light legibility scrim (not a heavy dark veil)
- **Animation preset:** `Expressive`, `Balanced`, `Minimal` + speed multiplier, bounciness toggle, and GPU blur toggle
- **Password style:** Expressive morphing shapes or simple dots, with hover/click pointer support
- **Redacted notifications:** App icon, name, relative time and count grouped by app (max 3, `+N more`); message text is never shown
- **Power actions:** Sleep, reboot and power off buttons in the bottom dock

## Building

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

### Dependencies

- `wayland-client`, `wayland-cursor`, `wayland-egl`, `wayland-protocols`
- `egl`, `glesv2` (OpenGL ES 3.0)
- `cairo`, `pangocairo`, `gdk-pixbuf-2.0`, `librsvg-2.0`, `xkbcommon`
- `pam` (`libpam`)

## Configuration file

`~/.config/logical/lock.json` (edited by the **Lockscreen** page in `logical-settings`, manifest
`data/40-logical-lock.json` → `/etc/logical-settings.d/`). Read at lock time. Colors come from
`~/.config/logical/colors.json` (prefers the freshest of `~/.local/state/logical/colors.json` and the quickshell paths); the
wallpaper from `wallpaper.json` (`wallpaperPath`) unless `"wallpaper"` is set in `lock.json`.
Redacted notifications are read-only from the `logical-notifications` history JSON
(`~/.cache/quickshell/notifications/notifications.json`, override via `notifications.stateFile`);
`org.freedesktop.Notifications` on D-Bus is never touched.

```json
{
  "clock": {"style": "expressive_dial|stacked|side|tall", "font": "Google Sans Flex", "size": 1.0,
            "weight": 0, "width": 0, "round": 0, "variableAxes": true,
            "hour24": true, "color": "primary|on_surface|secondary|tertiary"},
  "background": {"blur": 0.10, "scrim": 0.16},
  "animation": {"preset": "expressive|balanced|minimal", "speed": 1.0, "bouncy": true, "blur": true},
  "input": {"morph": true, "idleTimeout": 12},
  "status": {"show": true},
  "notifications": {"show": true, "maxCount": 3, "maxAgeSec": 1800, "stateFile": ""},
  "power": {"show": true},
  "wallpaper": ""
}
```

## Build variants

```bash
sudo dnf install pam-devel wayland-protocols-devel mesa-libEGL-devel mesa-libGLES-devel \
     wayland-devel libxkbcommon-devel cairo-devel pango-devel gdk-pixbuf2-devel \
     librsvg2-devel
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
ctest --test-dir build --output-on-failure
```

For UI work **without** `pam-devel`: `-DLOGICAL_LOCK_DEV_STUB_PAM=ON` builds an *insecure* binary whose
password is the literal `unlock`. Never install it.

## Testing safely

1. Install the PAM service: `sudo install -m644 data/pam.d/logical-lock /etc/pam.d/logical-lock`.
2. Before the first run, open a second TTY (Ctrl+Alt+F3) and log in, so you can recover with
   `pkill -9 logical-lock`. (A compositor keeps the session locked if the client dies; with Hyprland set
   `misc { allow_session_lock_restore = true }` and run `hyprctl --instance 0 'keyword misc:lockdead_screen_delay 1000'`
   style recovery, or start a new `logical-lock`.)
3. Try the dev build first (`./build/logical-lock`, password `unlock`), then the real PAM build.
4. If EGL/GLES3 can't initialise, `logical-lock` exits with code 2 **before** locking, so chain a fallback:
   `logical-lock || hyprlock`.

## Usage / binding

```ini
# hypridle.conf
general {
    lock_cmd = pidof logical-lock || logical-lock
    before_sleep_cmd = loginctl lock-session
    after_sleep_cmd = hyprctl dispatch dpms on
}
listener { timeout = 300  on-timeout = loginctl lock-session }
listener { timeout = 330  on-timeout = hyprctl dispatch dpms off  on-resume = hyprctl dispatch dpms on }
```

```lua
-- hyprland.lua
hl.bind("SUPER + L", hl.dsp.exec_cmd("pidof logical-lock || logical-lock || hyprlock"))
```
(`hyprland.conf` equivalent: `bind = SUPER, L, exec, pidof logical-lock || logical-lock || hyprlock`.)

## Controls

Type to open the pill · `Enter` submit · `Backspace` delete · `Esc` / `Ctrl+U` / inactivity collapse and wipe.
