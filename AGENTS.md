# AGENTS.md

Guidelines, architectural constraints, and engineering rules for the `logical-*` desktop project on Fedora + Hyprland.

## Stack & Architectural Constraints

- **Native C++ only.** Do not introduce heavy toolkits or runtimes (no GTK, Qt, Electron, Quickshell, QML, or extra scripting pipelines).
- **Reuse existing project infrastructure:** shared utilities, font loading, Material You / `matugen` palette parsing, config/state path helpers (`~/.local/state/logical/...`), and `logical-settings` API/schema conventions.
- **No hardcoded user paths** or theme values. Resolve wallpaper paths, colors, fonts, and user settings dynamically from config/state files, with safe fallbacks.
- **Minimal Wayland protocols:** bind only the protocols strictly required for the component (e.g., `ext-session-lock-v1` for the lockscreen via `wayland-client`). Do not pull in unrelated protocols or external wrapper daemons.
- **Atomic file writes:** when writing state/config files (themes, sequences, etc.), create parent directories first (`std::filesystem::create_directories`) and write atomically.

## Rendering & Performance Rules

- **Prefer `wayland-egl` + OpenGL ES 3.0** for GPU-accelerated effects (animated Dual-Kawase blur, SDF shapes/borders/vignettes, scaling/morphing animations) instead of heavy per-frame CPU rasterization or unnecessary Vulkan boilerplate.
- **Use Cairo strictly as an offscreen text/asset rasterizer** when paired with GLES3. Rasterize text (clock, date, status) into RGBA textures and re-upload **only when content, font, or variable-font axes actually change**.
- **If using pure Cairo**, cache expensive operations (e.g., blur a wallpaper surface once into a cached buffer and animate only `alpha`/`scale`).
- **Frame scheduling & idle efficiency:**
  - Drive animations with Wayland `frame` callbacks and `CLOCK_MONOTONIC` delta time using fixed sub-steps for spring physics (`stiffness`, `damping`, `velocity`).
  - **Stop requesting `frame` callbacks immediately** once animations settle and there is no active input (target 0% CPU/GPU wakeups while idle).
- **Non-blocking I/O & auth:** run blocking operations (such as `libpam` authentication) on a dedicated worker thread so rendering and Wayland event dispatch never stall. Perform PTY/socket writes non-blockingly (`O_NONBLOCK`).

## Security & Leak Prevention

- **Password & secret hygiene:**
  - Never log, print, or persist passwords or authentication buffers.
  - Wipe sensitive buffers immediately after verification using `explicit_bzero` (or a non-optimizable clear) — also on error paths, `Escape`, timeout, and exit.
- **Session lock correctness:**
  - Properly handle `ext_session_lock_v1.locked` and `finished` events; keep surfaces covering all outputs so desktop content never flashes through.
  - Call `unlock_and_destroy()` only after authentication succeeds and any exit animation finishes.
- **Resource & memory leak checks:**
  - Clean up every paired native resource on output removal, resize, reload, and shutdown: `wl_surface`, `wl_buffer`, `wl_egl_window`, `wl_callback`, `EGLSurface`, `EGLContext`, GL textures/framebuffers/programs/VAOs/VBOs, `cairo_t`, `cairo_surface_t`, file descriptors (`open`/`close`), and `xkb` state/keymap/context.
  - Cancel or drop pending `wl_callback` listeners before destroying their owning surface.
  - Guard all `fork`/`exec`/thread lifetimes carefully; join or cleanly stop worker threads before exiting.
  - Keep memory allocations out of hot per-frame render loops where possible (reuse scratch buffers, FBOs, and cached textures).
- **Graceful failure handling:** check return values for EGL/GLES3 initialization, shader compilation/linking, and Wayland protocol binding; report clear errors instead of silently continuing in a broken state.

## Motion & Design Conventions

- Follow **Material 3 Expressive** principles: bold typography, dynamic color roles (`primary`, `secondary`, `tertiary`, `error`, `on_surface`, `surface_container_high`, etc.), generous rounding, and crisp SDF geometry.
- Separate **spatial springs** (allow subtle snappy overshoot) from **effects springs** (opacity, blur, color — smoothly damped, no bounce).

## Git Workflow (Required)

- **Commit every single small, logical change immediately** as soon as it is complete and verified — do not wait until a full feature is finished and do not batch unrelated edits together.
  - Good commit granularity examples: adding a helper/struct, wiring a Wayland global, implementing a shader pass, fixing one leak/bug, adding one setting field, updating the build file.
- Verify the relevant build or check passes before committing.
- Write a clear, concise commit message describing **what** changed.
- **Always** append the following trailer at the end of every commit message (replace the model/agent name as appropriate):

> Co-Authored-by: Antigravity (Model Name, e.g. Gemini Neon) <antigravity@localhost>
