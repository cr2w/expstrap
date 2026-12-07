# expstrap Theme Gallery & JSON Schema (`v0.0.2-alpha`)

`expstrap` ships with **14 hand-crafted built-in JSON themes** in `expstrap/data/themes/`.
Switch themes live via `Settings -> Appearance` (`Ctrl+,`) or the Command Palette (`Ctrl+K` -> `theme:`).

| ID | Name | Mode | Accent | Background | Mood | Doc |
|---|---|---|---|---|---|---|
| `amoled` | **AMOLED Pitch** | Dark | `#3B82F6` | `#000000` | amoled: zero-nit OLED subpixels off, minimal hairline geometry | [`docs/themes/amoled.md`](themes/amoled.md) |
| `catppuccin-mocha` | **Catppuccin Mocha** | Dark | `#74C7EC` | `#1E1E2E` | catppuccin-mocha: soothing espresso surfaces with calm sapphire focus | [`docs/themes/catppuccin-mocha.md`](themes/catppuccin-mocha.md) |
| `deep-sea` | **Deep Sea** | Dark | `#5FB3B3` | `#1A2E33` | deep-sea: instrument panels aboard a quiet research vessel at night | [`docs/themes/deep-sea.md`](themes/deep-sea.md) |
| `ember` | **Ember** | Dark | `#D97706` | `#1C1714` | ember: a desk at dusk, lit by a single warm lamp | [`docs/themes/ember.md`](themes/ember.md) |
| `gruvbox-dark` | **Gruvbox Dark** | Dark | `#FE8019` | `#282828` | gruvbox-dark: warm retro-groove earth tones for long midnight sessions | [`docs/themes/gruvbox-dark.md`](themes/gruvbox-dark.md) |
| `macos-classic` | **macOS Classic** | Dark | `#0A84FF` | `#1E1E1E` | macos-classic: understated brushed graphite, 28px tab strip, and quiet Finder clarity | [`docs/themes/macos-classic.md`](themes/macos-classic.md) |
| `nord` | **Nord** | Dark | `#88C0D0` | `#2E3440` | nord: arctic polar night slate with a single glacier-frost accent | [`docs/themes/nord.md`](themes/nord.md) |
| `paper` | **Paper** | Light | `#B7410E` | `#FAF7F0` | paper: archival rag stock, fountain-pen ink, and a rust cloth spine | [`docs/themes/paper.md`](themes/paper.md) |
| `solarized-dark` | **Solarized Dark** | Dark | `#268BD2` | `#002B36` | solarized-dark: precision CIELAB lightness relationships for zero eye fatigue | [`docs/themes/solarized-dark.md`](themes/solarized-dark.md) |
| `terminal` | **Terminal** | Dark | `#00FF7F` | `#000000` | terminal: a crisp VT220 monochrome phosphor screen in a dark server room | [`docs/themes/terminal.md`](themes/terminal.md) |
| `tokyonight` | **Tokyo Night** | Dark | `#7AA2F7` | `#1A1B26` | tokyonight: rain-washed Shibuya asphalt after midnight under quiet indigo lamps | [`docs/themes/tokyonight.md`](themes/tokyonight.md) |
| `windows-7-aero` | **Windows 7 Aero** | Light | `#1E88E5` | `#FFFFFF` | windows-7-aero: frosted sky-blue DWM glass with crisp inner highlights | [`docs/themes/windows-7-aero.md`](themes/windows-7-aero.md) |
| `windows-98` | **Windows 98 Classic** | Light | `#000080` | `#FFFFFF` | windows-98: chiseled Win32 3D grey steel and navy active captions | [`docs/themes/windows-98.md`](themes/windows-98.md) |
| `windows-xp` | **Windows XP (Luna Blue)** | Light | `#0054E3` | `#FFFFFF` | windows-xp: summer 2002 Bliss hills, Tahoma pixel clarity, and tactile Luna chrome | [`docs/themes/windows-xp.md`](themes/windows-xp.md) |

## Creating a Custom Theme
Copy any `.json` file inside `expstrap/data/themes/`, give it a unique `"id"` and `"name"`, and select it in `Settings -> Appearance` or the Command Palette (`Ctrl+K`).
