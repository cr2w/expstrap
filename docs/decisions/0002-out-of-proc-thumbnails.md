# ADR 0002: Out-of-Process Thumbnail, Codec, and Shell Extension Isolation (`expstrap-thumbsvc.exe`)

- **Status:** Accepted (`v0.0.2-alpha`)
- **Date:** 2026-12-07

## Context

In `v0.0.1-alpha`, selecting or hovering over `.lrc` (synchronized lyric) files, `.mp4` videos with broken or missing third-party DirectShow/Media Foundation codecs, or invoking unstable COM shell extensions (`IShellItemImageFactory`, `IThumbnailProvider`, `IPreviewHandler`, `IContextMenu`) could trigger native heap corruption or access violations (`0xC0000005`) inside `expstrap.exe`. Worse, concurrent worker threads encountering the same faulty shell handler could trigger cascading unhandled-exception callbacks (`MessageBox` storms).

## Decision

1. **Dedicated Helper Process (`expstrap-thumbsvc.exe`):**
   - Shipped directly alongside `expstrap.exe` in the portable folder (~1 MB native binary).
   - Communicates over a per-parent-PID Windows Named Pipe (`\\.\pipe\expstrap-thumbsvc-<pid>`) using the compact `"EXTH"` binary+JSON wire framing (`Expstrap/Core/Ipc/ThumbnailProtocol.hpp`).
   - Enforces a strict **3-second per-request timeout** on the client side; hung worker calls are abandoned without blocking UI or directory enumeration threads.
   - Automatic supervisor restart with bounded exponential backoff (`1 s -> 2 s -> 5 s -> 10 s -> 30 s` cap) if a broken codec or shell DLL crashes the worker process.
2. **Direct Shell-Free `.lrc` & Text Reader:**
   - `.lrc` and known text/source extensions are **explicitly blocklisted** from `IShellItemImageFactory` / `IThumbnailProvider` / `IPreviewHandler` calls and are decoded directly in-memory with strict UTF-8 / UTF-16 BOM + odd-byte + lone-surrogate validation (`PreviewInspector`).
3. **Atomic Single-Instance Crash Coordinator (`CrashGuard`):**
   - `std::atomic_flag` latch guarantees at most **one** diagnostic dialog (`L"expstrap \u2014 Unexpected Error"`) per process lifetime, writing a structured report (`expstrap/data/logs/crash-YYYYMMDD-HHMMSS.log`) before clean exit.

## Consequences

- Zero UI freezes or main-process crashes when browsing folders with corrupt `.mp4` containers, broken HEVC/AV1 codecs, or buggy `.lrc` shell extensions.
- Portable footprint stays ~3 MB total (`expstrap.exe` + `expstrap-thumbsvc.exe`) with zero registry or service installation.
