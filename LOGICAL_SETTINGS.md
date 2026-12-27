# logical-settings — Manifest & Advanced Plugin API Reference

`logical-settings` is the unified, app-agnostic settings hub for the Logical OS ecosystem.
It has **zero hardcoded knowledge** of individual applications: any program can drop a JSON
manifest into `/etc/logical-settings.d/` and immediately gain a dedicated tab, inject
sections into shared ecosystem tabs (`Appearance`, `General`, `Bar`, `Desktop`, `Interface`,
`AI`, `Services`), manage its single user config file `~/.config/logical/<name>.json`, and
optionally ship a native Cairo + `logical-ui` **advanced-mode** plugin (`.so`).

---

## 1. Architecture & Config Layout

All user configs live under `~/.config/logical/` (respecting `$XDG_CONFIG_HOME`):

| File | Owner |
|---|---|
| `~/.config/logical/system.json` | Shared ecosystem settings (`appearance.*`, `language.ui`, `time.*`) |
| `~/.config/logical/bar.json` | `logical-bar` (bar, tray, workspaces, sidebars, audio, battery, night light, etc.) |
| `~/.config/logical/dock.json` | `logical-dock` (behavior, appearance, pinned items, folder popup state) |
| `~/.config/logical/ai.json` | `logical-ai` (accounts, selected provider/model, proxy, DNS, UI sizing) |
| `~/.config/logical/snip.json` | `logical-snip` (save paths, region selector, lens, screen recording defaults) |
| `~/.config/logical/widgets.json` | `logical-widgets` (clock, weather, parallax, custom widget states, AI meta) |
| `~/.config/logical/picker.json` | `logical-picker` (view mode, sorting, preview, window geometry, last dir) |
| `~/.config/logical/<app>.json` | Any third-party app whose manifest sets `"config": "<app>"` |

Colors are read from matugen output (`~/.local/state/logical/colors.json`, falling back to
`~/.local/state/user/generated/colors.json` and `~/.local/state/quickshell/user/generated/colors.json`).
There is **no dependency** on `~/.config/illogical-impulse/config.json`.

Writes are always **atomic** (read fresh → patch dotted keys → write `<file>.lset.tmp` →
`rename`), preserving untouched keys owned by the running application (such as credentials,
chat history, or runtime widget positions).

---

## 2. Discovery Paths, Priority & Live Reload

### Manifest directories (lowest → highest priority; later overrides matching `id`)
1. `/usr/share/logical-settings/manifests.d/` *(bundled standard slots & system defaults)*
2. `/etc/logical-settings.d/` *(system RPM/package drop-ins — **recommended for apps**)*
3. `~/.config/logical-settings/manifests.d/` *(user overrides)*

Override for testing with colon-separated env var `LOGICAL_SETTINGS_MANIFEST_DIRS`.

### Module catalog directories
1. `/usr/share/logical-settings/modules.d/`
2. `/etc/logical-settings.d/modules/`
3. `~/.config/logical-settings/modules.d/`

Override with `LOGICAL_SETTINGS_MODULE_DIRS`. Apps may also embed a `"module": { ... }`
object directly inside their manifest JSON.

### Plugin search paths (`mode: "advanced"`)
1. Absolute path (if `plugin` starts with `/` or `~`)
2. Relative to the manifest's directory
3. Colon-separated `LOGICAL_SETTINGS_PLUGIN_DIRS`
4. `/usr/lib64/logical-settings/plugins/`
5. `/usr/lib/logical-settings/plugins/`
6. `/usr/local/lib64/logical-settings/plugins/` and `/usr/local/lib/logical-settings/plugins/`
7. `~/.config/logical-settings/plugins/`

All manifest, module, and `~/.config/logical/` directories are watched via `inotify` for
automatic live reload.

---

## 3. CLI & Single-Instance IPC

```bash
logical-settings                        # Open window (or focus existing instance)
logical-settings --page bar             # Open a specific tab by page id
logical-settings --app logical-ai       # Jump to an app's primaryPage & primarySection
logical-settings --section logical-widgets.clock  # Scroll & highlight a specific section
logical-settings logical-dock           # Positional shorthand (page, app, or section id)
logical-settings --rescan               # Trigger manifest reload in running instance
logical-settings --list                 # Print discovered pages, sections, modules & errors
logical-settings --quit                 # Close running instance
```

Programs should wire their **Settings** button to `logical-settings --app <manifest-id>`
(or `--section <section-id>`).

IPC Unix socket: `$XDG_RUNTIME_DIR/logical-settings.sock` (fallback
`/tmp/logical-settings-<uid>.sock`). Supported commands: `open`, `open page <id>`,
`open app <id>`, `open section <id>`, `rescan`, `quit`.

---

## 4. Standard Tabs & Priorities

Standard tab slots shipped in `00-standard-pages.json` (`hideIfEmpty: true` — hidden if no
manifest contributes sections to them):

| `id` | Title | Icon | Priority | Typical use |
|---|---|---|---|---|
| `appearance` | Appearance | `palette` | `10` | Theme palette, transparency, typography |
| `general` | General | `browse` | `20` | Language, time, audio, battery, power, defaults |
| `bar` | Bar | `toast` (180°) | `30` | Top/side bar, workspaces, tray, sidebars |
| `desktop` | Desktop | `wallpaper` | `40` | Desktop clock, weather, parallax, widgets |
| `interface` | Interface | `bottom_app_bar` | `50` | Dock, screen snip, file picker, overlays |
| `ai` | AI | `neurology` | `60` | AI accounts, proxy, DNS, assistant UI |
| `services` | Services | `settings` | `70` | Background daemons & integrations |
| `modules` | Modules *(built-in)* | `extension` | `9999` | Core & optional RPM package manager |

Any manifest can:
- **Inject sections into an existing tab** by setting `"page": "interface"` (or any id).
- **Create its own tab** by declaring an entry in `"pages": [...]` or referencing a new
  `"page"` id in a section (auto-created with title-cased id).
- **Order tabs and sections** with integer `"priority"` (lower values appear first).

---

## 5. Manifest JSON Schema

```json
{
  "id": "my-app",
  "name": "My App",
  "config": "my-app",
  "priority": 100,
  "primaryPage": "my-app",
  "primarySection": "my-app.general",
  "pages": [
    {
      "id": "my-app",
      "title": "My App",
      "icon": "auto_awesome",
      "iconRotation": 0,
      "priority": 80,
      "hideIfEmpty": false,
      "mode": "declarative",
      "plugin": ""
    }
  ],
  "sections": [
    {
      "id": "my-app.general",
      "page": "my-app",
      "title": "General",
      "description": "Optional subtitle",
      "icon": "tune",
      "priority": 10,
      "config": "my-app",
      "mode": "declarative",
      "plugin": "",
      "onChange": "",
      "visibleWhen": "",
      "items": []
    }
  ],
  "module": {
    "package": "my-app",
    "name": "My App",
    "description": "Short summary shown in Modules tab",
    "icon": "auto_awesome",
    "required": false,
    "priority": 120,
    "launchCommand": "my-app",
    "postInstallCommand": "",
    "preRemoveCommand": "pkill -x my-app || true"
  }
}
```

### Top-level fields
| Field | Type | Description |
|---|---|---|
| `id` | string | Unique manifest id (defaults to filename stem). Higher-priority dirs override matching `id`. |
| `name` | string | Display name shown in the Modules → Loaded Manifests list. |
| `config` | string | Default config target (`"my-app"` → `~/.config/logical/my-app.json`, or an absolute/`~/` path). |
| `priority` | int | Tie-break sort order (default `100`). |
| `primaryPage` | string | Target tab for `--app <id>`. Defaults to first section's `page`. |
| `primarySection` | string | Target section highlighted by `--app <id>`. |
| `pages` | array | Optional tab declarations/overrides. Set `"mode": "advanced"` + `"plugin"` for a full-page native Cairo plugin. |
| `sections` | array | Ordered section cards injected into any `page`. |
| `module` | object | Optional package registration for the built-in **Modules** tab. |

### Dotted JSON keys
Every control's `"key"` addresses nested JSON objects using dot notation, e.g.
`"proxy.port"` reads/writes `doc["proxy"]["port"]` in `~/.config/logical/<config>.json`.
Missing parent objects are created automatically on write.

### `onChange` hook
Optional shell command executed detached (`bash -c`) after a value is atomically saved.
Can be set per item or per section (item overrides section).

---

## 6. Declarative Control Types (`items`)

Common fields on every item:

| Field | Description |
|---|---|
| `type` | One of: `toggle`, `choose`, `stepper`, `slider`, `input`, `list`, `color`, `button`, `info`, `row`, `subsection`, `divider` |
| `id` | Optional stable id (used to cache Markdown for `info` blocks) |
| `key` | Dotted JSON key (required for value controls) |
| `config` | Optional override for config target file |
| `label` | Primary label (alias: `title`) |
| `description` | Subtitle / helper text (aliases: `subtitle`, `text`) |
| `icon` | Material Symbols Rounded ligature name |
| `default` | Fallback JSON value before the key exists on disk |
| `visibleWhen` | Condition expression — hides item when false |
| `enabledWhen` | Condition expression — dims & disables item when false |
| `onChange` | Detached shell command run after saving |

### `toggle`
Boolean switch row (`lui::drawSwitchRow`).
```json
{ "type": "toggle", "key": "autostart", "label": "Launch on login", "description": "Start daemon automatically", "default": true }
```

### `choose`
Single-choice selector. Styles: `"chips"` (default, flow-wrapped M3 chips with optional
icons), `"segmented"` (`lui::drawSegmentedBar`), or `"dropdown"` (`lui::drawDropdownTrigger`
+ floating `lui::drawMenu`).

Each option can write a single `"value"` to `"key"`, OR write multiple keys atomically with
`"sets"`:
```json
{
  "type": "choose",
  "style": "chips",
  "label": "Bar position",
  "options": [
    { "label": "Top", "icon": "arrow_upward", "sets": { "bar.bottom": false, "bar.vertical": false } },
    { "label": "Bottom", "icon": "arrow_downward", "sets": { "bar.bottom": true, "bar.vertical": false } }
  ]
}
```

### `stepper`
Numeric `− value +` row (`lui::drawStepperRow`). Supports `min`, `max`, `step`, `scale`
(`display = stored * scale`), `integer` (`true`/`false`), `unit`.
```json
{ "type": "stepper", "key": "height", "label": "Dock height", "min": 42, "max": 96, "step": 2, "integer": true, "unit": "px", "default": 56 }
```

### `slider`
Material 3 Expressive continuous/stepped slider with live drag commit, `min`, `max`, `step`,
`scale`, `integer`, `unit`, optional `icon`, and optional `stopIndicators` (array of display values).
```json
{ "type": "slider", "key": "opacity", "label": "Opacity", "icon": "opacity", "min": 0, "max": 100, "step": 5, "scale": 100, "integer": true, "unit": "%", "default": 0.8 }
```

### `input`
Single-line text field (`lui::drawTextField`) with full UTF-8 editing, clipboard, and
optional `"password": true` (adds visibility eye toggle). Commits on Enter, focus loss, or
window close.
```json
{ "type": "input", "key": "proxy.password", "label": "Password", "placeholder": "Optional", "password": true }
```

### `list`
Ordered string array editor with reorder arrows, delete button, and inline add field.
`"protectedValues"` prevents removing/reordering required entries (e.g. `["apps"]`).
```json
{ "type": "list", "key": "pinnedApps", "label": "Pinned apps", "placeholder": "Desktop entry id...", "protectedValues": ["apps"] }
```

### `color`
Color swatch preview + hex input (`#RRGGBB` or `#AARRGGBB`).
```json
{ "type": "color", "key": "accent", "label": "Accent color", "default": "#b9c3ff" }
```

### `button`
Action button (`style`: `"filled"`, `"tonal"`, `"outlined"`, `"text"`).

| `action` | Behavior |
|---|---|
| `exec` | Runs `target` detached via `bash -c` |
| `open_file` | Creates directory if needed and runs `xdg-open <target>` |
| `open_url` | Opens URL with `xdg-open` |
| `copy_text` | Copies `target` to clipboard via `wl-copy` |
| `open_page` | Navigates to tab id |
| `open_app` | Navigates to manifest id's primary page/section |
| `open_section` | Scrolls to & highlights section id |
| `rescan` | Reloads all manifests & configs |

```json
{ "type": "button", "style": "tonal", "icon": "folder_open", "label": "Open Folder", "action": "open_file", "target": "~/.config/my-app" }
```

### `info`
Styled notice banner supporting Markdown via `lui::MarkdownDoc`. Set `"isError": true` for
error container styling.
```json
{ "type": "info", "icon": "info", "description": "Changes apply **immediately** via `inotify`." }
```

### Layout containers
- `"row"`: arranges child `"items"` horizontally (stacks vertically when narrow `< 420px`).
- `"subsection"`: titled indented group with a primary accent bar (`"label"` + `"items"`).
- `"divider"`: subtle horizontal separator line.

---

## 7. Condition Expressions (`visibleWhen`, `enabledWhen`)

Boolean expressions evaluated against the item/section's active JSON config (falling back
to manifest `"default"` values if a key is absent):

- Operators: `||`, `&&`, `!`, `==`, `!=`, `<`, `<=`, `>`, `>=`, parentheses `( ... )`
- Literals: `true`, `false`, `null`, numbers (`42`, `0.5`), strings (`'direct'`, `"cookie"`)
- Identifiers: dotted JSON keys (e.g. `proxy.mode`, `clock.cookie.dialNumberStyle`)

Examples:
- `"visibleWhen": "proxy.mode != 'direct'"`
- `"visibleWhen": "appearance.transparency.enable && !appearance.transparency.automatic"`
- `"enabledWhen": "clock.cookie.dialNumberStyle == 'dots' || clock.cookie.dialNumberStyle == 'full'"`

---

## 8. Advanced Mode: Native Cairo + `logical-ui` Plugins

When declarative widgets aren't enough (e.g. interactive account managers, custom graphs,
drag-and-drop editors), set `"mode": "advanced"` and `"plugin": "my-plugin.so"` on a
**section** or **page**.

If a section plugin fails to load, `logical-settings` renders an error notice card and any
declarative fallback `"items"` defined in the same section.

### Header & Build
Include `<logical-settings/PluginAPI.hpp>` (ships in `logical-settings-devel` / pkg-config
`logical-settings` / CMake `logical-settings::plugin-api`).

```cmake
find_package(logical-settings CONFIG REQUIRED)
find_package(logical-ui 1 REQUIRED)

add_library(my-settings-plugin SHARED my_plugin.cpp)
target_link_libraries(my-settings-plugin PRIVATE
    logical-settings::plugin-api
    logical-ui::logical-ui
)
set_target_properties(my-settings-plugin PROPERTIES PREFIX "")
install(TARGETS my-settings-plugin
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/logical-settings/plugins"
)
```

### C++20 Example (`lset::AdvancedSection` + `LSET_EXPORT_PLUGIN`)
```cpp
#include <logical-settings/PluginAPI.hpp>

class MySection final : public lset::AdvancedSection {
public:
  MySection(const LsetHostApi *host, std::string sectionId, std::string configName)
      : AdvancedSection(host, std::move(sectionId), std::move(configName)) {}

  // Return desired height in px (or < 0 on a full-page plugin to scroll internally)
  double measureHeight(double width) override { return 120.0; }

  void render(cairo_t *cr, const lui::Theme &theme, lui::Rect area,
              uint64_t nowMs) override {
    lui::drawCard(cr, {.rect = area,
                       .cornerRadius = 14.0,
                       .background = theme.colors.colLayer2,
                       .darkmode = theme.m3.darkmode,
                       .specularRim = false});
    lui::drawText(cr, "Hello from Cairo!", theme.fontMain, 15.0,
                  theme.colors.colOnLayer0, area.x + 16, area.y + 16,
                  area.w - 32, 24, lui::TextAlign::Left, false, 600);
  }
};

LSET_EXPORT_PLUGIN(MySection)
```

### `LsetHostApi` capabilities (wrapped on `lset::AdvancedSection`)
- `requestRedraw()` — schedule a Wayland frame
- `setCursor(LsetCursorKind)` — update pointer cursor shape
- `showToast(msg, isError)` — display host snackbar
- `readConfigText(cfg)` / `writeConfigText(json, cfg)` — atomic access to `~/.config/logical/<cfg>.json`
- `openPage(pageId)` — navigate host to another tab
- `spawnDetached({"cmd", "arg"})` — launch external command detached
- Optional async integration: override `wakeupFd()` and `processWakeup()` to plug an
  `eventfd`/pipe directly into the host `poll()` loop.

> **Note:** Never include `<logical-ui/Components.hpp>` in plugins — use
> `#include <logical-ui/LogicalUI.hpp>` (provided by `PluginAPI.hpp`).

---

## 9. Modules Tab & Package Management

`logical-settings` always appends a built-in **Modules** tab powered by `logical-pkg`
(`rpm -q` + `sudo` + `dnf -y` streamed over PTY with inline password prompt, live progress
bar, stage pills, and expandable log).

- `"required": true` → rendered under **Core Components** with a `Required` badge and no
  Remove button (e.g. `logical-bar`, `logical-settings`, `logical-ui`).
- `"required": false` → rendered under **Optional Modules** with **Install** / **Remove**
  actions, optional **Launch** button (`launchCommand`), and **Settings** jump button
  (`primaryPage` / manifest link).
- After successful install/remove, `postInstallCommand` / `preRemoveCommand` runs detached
  and manifests are automatically rescanned so tabs appear/disappear live.
