#pragma once
/// @file CrashGuard.hpp
/// @brief Crash-safety subsystem for expstrap v0.0.2-alpha:
///        - Single-instance atomic crash guard (zero re-entrancy / zero stacked dialogs)
///        - UTF-16 safe Unicode dialog title (`L"expstrap \u2014 Unexpected Error"` — zero mojibake)
///        - Crash report generator writing `expstrap/data/logs/crash-YYYYMMDD-HHMMSS.log` with
///          exception code, module, fault address, loaded modules, last 200 log ring lines, and environment
///        - `SafeNative::invoke` SEH / VEH / POSIX-signal hardware access-violation sandbox
///          converting `EXCEPTION_ACCESS_VIOLATION` (`0xC0000005`) into a recoverable `NativeCrashException`

#include <atomic>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core::crash {

/// @summary Typed C++ exception thrown when `SafeNative::invoke` catches a hardware fault (e.g. `0xC0000005`).
class NativeCrashException final : public std::exception {
public:
    NativeCrashException(uint32_t code, uintptr_t address, std::string context)
        : code_(code), address_(address), context_(std::move(context)) {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "Native hardware exception 0x%08X at 0x%llX in [%s]",
                      code_, static_cast<unsigned long long>(address_), context_.c_str());
        what_ = buf;
    }

    uint32_t exception_code() const noexcept { return code_; }
    uintptr_t fault_address() const noexcept { return address_; }
    const std::string& context() const noexcept { return context_; }
    const char* what() const noexcept override { return what_.c_str(); }

private:
    uint32_t code_ = 0;
    uintptr_t address_ = 0;
    std::string context_;
    std::string what_;
};

struct CrashReportInfo {
    uint32_t fault_code = 0;
    uintptr_t fault_address = 0;
    std::string fault_module;
    std::string summary;
    std::string thread_name;
    std::vector<std::string> loaded_modules;
    std::vector<std::string> stack_frames;
};

struct HandledCrashOutcome {
    bool handled_first_time = false; // false if re-entrant secondary crash suppressed
    std::filesystem::path crash_log_path;
    std::wstring dialog_title;       // Guaranteed L"expstrap \u2014 Unexpected Error"
    std::string dialog_body_utf8;
};

/// @summary Process-wide crash writer, ring-buffer tail recorder, and single-entry dialog coordinator.
class CrashCoordinator {
public:
    static CrashCoordinator& instance() noexcept;

    void configure(std::filesystem::path logs_dir, bool headless_or_test_mode = false);
    void set_ui_dialog_callback(std::function<void(const HandledCrashOutcome&)> cb);

    /// @summary Append a line to the lock-protected in-memory 200-line ring buffer (survives logger teardown).
    void record_log_line(std::string_view line);
    std::vector<std::string> snapshot_recent_logs() const;

    /// @summary Reset the single-dialog atomic latch (for unit tests only).
    void reset_latch_for_testing() noexcept;
    uint32_t suppressed_reentrant_count() const noexcept { return reentrant_suppressed_.load(); }

    /// @summary Install Win32 `SetUnhandledExceptionFilter` + `AddVectoredExceptionHandler` + `std::set_terminate`.
    void install_process_handlers();

    /// @summary Record an unhandled managed/C++ or native crash; guarantees at most ONE crash dialog per process run.
    HandledCrashOutcome handle_unhandled_crash(const CrashReportInfo& info);

    /// @summary Canonical Unicode dialog title (`expstrap — Unexpected Error`) verified free of Windows-1252 mojibake.
    static std::wstring canonical_dialog_title_wide();
    static std::string canonical_dialog_title_utf8();

private:
    CrashCoordinator() = default;

    mutable std::mutex ring_mutex_;
    std::vector<std::string> recent_ring_;
    size_t ring_write_pos_ = 0;
    bool ring_wrapped_ = false;

    std::filesystem::path logs_dir_;
    bool headless_mode_ = false;
    std::atomic<int> crash_latch_{0};
    std::atomic<uint32_t> reentrant_suppressed_{0};
    std::function<void(const HandledCrashOutcome&)> dialog_cb_;

    std::filesystem::path write_crash_file(const CrashReportInfo& info) const;
};

/// @summary Guard utility around risky third-party / Win32 / shell calls.
///          Captures `EXCEPTION_ACCESS_VIOLATION` (`0xC0000005`), `EXCEPTION_IN_PAGE_ERROR`,
///          stack buffer / divide faults inside the guarded scope and converts them to `NativeCrashException`
///          without killing `expstrap.exe`.
class SafeNative {
public:
    /// @summary Execute `fn` inside a hardware-exception sandbox; throws `NativeCrashException` on AV.
    static void invoke_or_throw(std::string_view context_name, const std::function<void()>& fn);

    /// @summary Execute `fn` inside a hardware-exception sandbox; returns `false` and populates `error_out` on AV or C++ exception.
    static bool try_invoke(
        std::string_view context_name,
        const std::function<void()>& fn,
        std::string* error_out = nullptr) noexcept;

    /// @summary Test hook for §0.4 acceptance verification: deliberately dereference a null/invalid pointer inside a native function.
    static void trigger_intentional_access_violation_for_test();
};

} // namespace expstrap::core::crash
