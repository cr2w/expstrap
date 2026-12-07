# Better prompt & default-worthy explorer ideas

Two deliverables, both grounded in the 0.0.4 codebase state (December 2026).

---

## Part 1 — A better prompt for the next agent round

Paste this (edited to taste) instead of the original 0.0.4 request. It keeps the
rejection list short, makes acceptance criteria testable, and tells the agent
what "fast" is allowed to mean so it stops guessing:

```
You are working on expstrap (native C++20 / Win32 / Direct2D file manager),
repo shipri/expstrap, branch arena/8333feea-expstrap.

HARD RULES
- No long sleeps or polling: every wait must be a bounded check (max ~5 s),
  never a blind setTimeout loop. If you need a condition, build the condition
  into the tooling (ctest, port probe, log match) — not into sleep.
- No commit without the full test suite green (cmake --build + ctest).
- Windows runtime is NOT verifiable from this Linux sandbox. Never claim
  runtime verification; label every Windows-only feature
  "build-verified only, smoke test pending" in the changelog.
- Keep everything portable: no hardcoded C:\Users\<user>\... joins; use
  SHGetKnownFolderPath / known-folder URIs already used in the codebase.
- Minimal diffs. Do not rewrite chrome/theme/layout wholesale when a targeted
  fix suffices. Reuse draw_vector_icon / draw_rect_themed / hit_zones_.

GOAL (priority order)
1. <one sentence: the user-visible thing>
2. <second item, or "stop here">

ACCEPTANCE
- ctest green; new behavior covered by at least one automated test where the
  logic is testable off-Windows (schema/parser/filter logic), otherwise note it.
- One commit per coherent item. Conventional-commit prefix (fix:/feat:).
- CHANGELOG entry under [x.y.z] with a "Build-verified only" note for
  Windows-path-specific code.
- Report at the end: what was implemented vs. merely scaffolded, what is
  unverifiable here, and what remains.

NON-GOALS
- <list explicitly; e.g. "no legacy Win32 list-view rewrite", "no settings-schema
  renames without migration", "no removal of experimental file-dialog code">
```

Why this shape works:
- **Hard rules first** kills the two failure modes this repo actually hit: blind
  sleeps and "it compiled, ship it" overconfidence.
- **Priority-ordered goal** stops the agent from doing 5 of 25 items and calling
  the tracker done.
- **Acceptance is checkable** (green ctest, changelog, commit hygiene) — the
  agent cannot claim done without evidence.
- **Non-goals** are as important as goals for an explorer-sized codebase with
  experimental opt-in surfaces.

---

## Part 2 — Additional things that belong in the explorer by default

Ordered by (user value ÷ implementation risk) on top of 0.0.4. None of these
already shipped; all fit existing architecture.

### Tier A — small, high value, low risk

1. **In-memory incremental search as the default *within-folder* filter** — already
   landed in 0.0.4 (`append_type_to_search_utf8`), but surface it in the UI: a
   subtle "filtering: <q>" chip in the status bar + `Esc` clears (done). Next
   step: show match count live.
2. **Breadcrumb with editable segments** — `shell:Home` ids are already resolved;
   render each breadcrumb segment as a dropdown of siblings (one
   `SHGetIDispatch`/`IShellFolder` call per segment, cached). Massive win over
   typing paths; cheaper than the address bar blur.
3. **Copy path with variants on one chord** — `Ctrl+C` path, `Ctrl+Shift+C` no-extension
   path, `Ctrl+Alt+C` file:// URI, `Ctrl+Win+C` UNC normalized. The plumbing
   (`cmd_copy_path(full, no_ext)`) exists.
4. **Inline rename validation hint** — red underline + tooltip when the new name
   is invalid (`:*?"<>|`), illegal (`CON`, `NUL`, `COM1..9`), or collides — all
   computable synchronously; zero shell calls.
5. **One-key "Open containing folder"** (`Shift+Enter`) for search results and
   pinned items — currently only reachable via context menu.

### Tier B — medium effort, big payoff

6. **Saved searches as sidebar nodes** — `searches.json` next to `sidebar.json`;
   render under a "Saved" group using the existing sidebar group renderer
   (`is_dynamic_*` + dynamic population already exists for drives/MTP). Clicking
   opens the search in-place via `run_search`.
7. **Per-folder view memory** — `folder_templates.json` exists but only applies
   on cold open; extend it to remember *your* sort/view per folder automatically
   (invisible persistence, opt-out in Behavior). Explorer still can't do this.
8. **Quick Look with arrow-key navigation while open** — Space opens, Up/Down
   moves selection and swaps the preview live (WIC decode is already async with
   viewport epoch). This is the single "wow" feature Macs get for free.
9. **Grid layout density toggle** — one key (`Ctrl+Shift+G`) cycles dense / normal /
   comfortable (icon size, row height, padding) on top of existing `ViewMode`.

### Tier C — worth scoping, needs design

10. **First-class virtual "Recents" with delete-from-view** — `shell:Recent`
    resolved as a real node with `std:remove_from_recent` (metadata-only delete,
    opt-in). Privacy-conscious: off by default.
11. **Checksum-verified copy** — optional SHA-256 verification after file ops
    (`copy_iyes` → `IFileOperation` already used; wrap with `bcrypt` verify),
    surfaced as a thin themed banner. Big trust win for large copies to NAS.
12. **Theme-aware taskbar thumbnail** — on Windows 11, DPI-aware taskbar buttons
    with accent-tinted thumbnail preview; needs ITaskbarList3 wiring.

### Deliberately *not* recommended as defaults

- **Plugins loading third-party shell extensions in-process** — the thumb-service
  isolation model is the app's crash story; weakening it by default undoes 0.0.3.
- **IFilter / content indexing of the whole profile by default** — 0.0.3 explicitly
  removed that startup cost; if it returns, it returns on opt-in.
- **Any tab-overlap with Windows Snap Layouts shortcut collisions** (Win+arrow
  territory) — keep Win+E semantics identical to Explorer.

### Housekeeping idea for the tracker

Convert the 25-item 0.0.4 list into "area × maturity" rows (chrome / fileops /
search / media / sidebar / dialogs) with a build-verified vs runtime-verified
column. It makes the next round trivially resumable and impossible to lose items
into prose like this file.
