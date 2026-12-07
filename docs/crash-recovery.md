# Crash Isolation & Diagnostic Recovery (`v0.0.2-alpha`)

`expstrap` is engineered so third-party Windows shell extensions, broken DirectShow / Media Foundation video codecs, or malformed files cannot take down your file manager session or flood your screen with error dialogs.

## 1. Out-of-Process Worker (`expstrap-thumbsvc.exe`)

All untrusted shell/codec operations run inside `expstrap-thumbsvc.exe` over a per-PID Named Pipe (`\\.\pipe\expstrap-thumbsvc-<pid>`):
- `IShellItemImageFactory` & `IThumbnailProvider` shell thumbnail extraction
- `.mp4` / `.mkv` / `.webm` video frame thumbnails & codec inspection
- PDF and Office document preview extraction
- Isolated third-party shell verb inspection (`Settings -> Context menu -> Run Shell Extensions Out of Process`)

If a buggy codec or shell DLL crashes `expstrap-thumbsvc.exe`:
1. `expstrap.exe` stays completely responsive and renders a clean fallback filetype icon.
2. Each IPC call has a hard **3-second timeout** so hung network/codec calls never stall scrolling.
3. The worker supervisor restarts `expstrap-thumbsvc.exe` with bounded exponential backoff (`1 s -> 2 s -> 5 s -> 10 s -> 30 s`).

## 2. Shell-Free `.lrc` & Text Decoding

`.lrc` synchronized lyric files and source/text files bypass `IShellItemImageFactory` and `IPreviewHandler` completely. `PreviewInspector` reads raw bytes directly, validates UTF-8 / UTF-16 LE / UTF-16 BE (handling odd byte lengths and unpaired surrogates without UB), and parses `[mm:ss.xx]` timestamps in-memory.

## 3. Single-Instance Crash Coordinator & Logs

If an unrecoverable fault ever reaches `expstrap.exe`:
- An atomic `std::atomic_flag` latch guarantees **at most one** error dialog (`expstrap — Unexpected Error`) can appear—re-entrant or multi-thread crashes are counted and suppressed.
- A full diagnostic report is written to:
  ```text
  expstrap/data/logs/crash-YYYYMMDD-HHMMSS.log
  ```
  containing the OS build, architecture, `expstrap` version, exception code, fault address, faulting module (`GetModuleHandleExW`), stack frames, and the last 200 structured log lines.
- From the dialog you can **Restart expstrap** (`Yes`), **Open Logs Folder** (`No`), or **Close** (`Cancel`).
