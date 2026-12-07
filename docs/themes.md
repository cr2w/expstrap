# Theme Engine & JSON Schema (`docs/themes.md`)

`expstrap` features a live, zero-restart JSON theme engine that styles the entire application — including tabs, navigation toolbar, breadcrumbs, sidebar tree, virtualized file list, preview pane, dialogs, and the custom two-layer context menu.

---

## Installing or Creating a Theme

Drop any `.json` file into:

```text
expstrap/data/themes/<your-theme-id>.json
```

Switch themes instantly via:
- The **Themes** toolbar button (opens the live **Theme Switcher & Editor** with an **Open Themes Folder** button)
- **Command Palette** (`Ctrl+K` / `Ctrl+Shift+P` -> type `theme`)
- **First-Run Quick Setup** overlay on the Home page

---

## Built-in Shipped Themes (13)

| Theme ID | Display Name | Style Highlights |
|---|---|---|
| `default` | Default Dark | Clean slate charcoal with crisp blue accents |
| `amoled` | AMOLED Black | Pure `#000000` background for OLED displays |
| `windows-xp` | Windows XP (Luna Blue) | Classic `#ECE9D8` surfaces, Luna blue accents, 3D bevels, `Tahoma` font |
| `windows-98` | Windows 98 Classic | `#C0C0C0` silver surfaces, navy `#000080` selection, sharp 3D bevels, `0px` radii |
| `windows-7-aero` | Windows 7 Aero | Translucent sky-blue glass accents and crisp light surfaces |
| `macos-like` | macOS Finder Dark | Traffic-light window dots, `10px` rounded corners, `#0A84FF` accent |
| `cyberpunk` | Cyberpunk 2099 | Deep violet `#0B0716`, neon cyan `#00F0FF` & magenta `#FF007F`, scanlines |
| `crt-terminal` | CRT Phosphor Terminal | `#33FF66` phosphor green on black, `Consolas` monospace, CRT scanlines |
| `paper` | Warm Paper | Editorial cream `#FAF6EE`, terracotta `#B85D3B` accent, `Georgia` serif |
| `nord` | Nord Frost | Arctic `#2E3440` palette with `#88C0D0` frost accents |
| `gruvbox` | Gruvbox Dark | Retro warm `#282828` dark with `#FE8019` / `#FABD2F` accents |
| `expstrap-original-1` | Ember (expstrap Original) | Warm ember orange `#FF6B2B` accents on deep `#161517` charcoal |
| `expstrap-original-2` | Deep Sea (expstrap Original) | Low-contrast abyssal teal `#2DD4BF` on `#0D1B22` |

---

## Theme JSON Reference

Colors accept `#RRGGBB` or `#RRGGBBAA` hex strings:

```json
{
  "id": "expstrap-original-1",
  "name": "Ember (expstrap Original)",
  "author": "expstrap",
  "isDark": true,
  "fontFamily": "Segoe UI",
  "monoFont": "Consolas",
  "iconSet": "fluent",
  "colors": {
    "background": "#161517",
    "surface": "#201E22",
    "surfaceAlt": "#2A272D",
    "sidebar": "#131214",
    "toolbar": "#1B191D",
    "tabActive": "#2B2629",
    "tabInactive": "#161517",
    "menuBg": "#211E22F8",
    "menuHover": "#FF6B2B42",
    "accent": "#FF6B2B",
    "accentHover": "#FF8C54",
    "selectionBg": "#FF6B2B3A",
    "hoverBg": "#FF8C5418",
    "textPrimary": "#F6F1EE",
    "textSecondary": "#C2B5AD",
    "textMuted": "#857973",
    "border": "#383135",
    "bevelLight": "#FFFFFF00",
    "bevelShadow": "#00000000",
    "danger": "#EB5757",
    "success": "#44CC88"
  },
  "metrics": {
    "cornerRadius": 6,
    "menuRadius": 8,
    "buttonRadius": 5,
    "rowHeight": 28,
    "sidebarWidth": 225,
    "previewWidth": 290,
    "padding": 8,
    "borderWidth": 1,
    "fontSize": 13,
    "monoFontSize": 12
  },
  "effects": {
    "classicBevels": false,
    "scanlines": false,
    "glassBlur": false,
    "trafficLights": false,
    "wallpaperOpacity": 0,
    "wallpaperPath": ""
  }
}
```
