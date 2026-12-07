#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <chrono>
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <psapi.h>
  #include <shellapi.h>
  #ifdef exception_code
    #undef exception_code
  #endif
#endif

namespace expstrap::core::crash {

namespace {

constexpr size_t kMaxRingLines = 200;

thread_local bool      tl_in_safe_native_scope = false;
thread_local jmp_buf   tl_safe_jmp_buf{};
thread_local uint32_t  tl_caught_code = 0;
thread_local uintptr_t tl_caught_addr = 0;

std::string timestamp_compact_utc() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#if defined(_WIN32)
    gmtime_s(&tm_buf, &tt);
#else
    gmtime_r(&tt, &tm_buf);
#endif
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return buf;
}

#if defined(_WIN32)

bool is_hardware_fault_code(DWORD code) noexcept {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_DATATYPE_MISALIGNMENT:
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_STACK_OVERFLOW:
            return true;
        default:
            return false;
    }
}

std::string module_name_for_address(uintptr_t addr) {
    if (addr == 0) return "(null)";
    HMODULE hMod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr),
            &hMod) && hMod) {
        wchar_t path[MAX_PATH + 1]{};
        const DWORD len = GetModuleFileNameW(hMod, path, MAX_PATH);
        if (len > 0) {
            int n = WideCharToMultiByte(CP_UTF8, 0, path, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
            if (n > 0) {
                std::string out(static_cast<size_t>(n), '\0');
                WideCharToMultiByte(CP_UTF8, 0, path, static_cast<int>(len), out.data(), n, nullptr, nullptr);
                return out;
            }
        }
    }
    return "(unknown module)";
}

std::vector<std::string> enumerate_loaded_modules() {
    std::vector<std::string> mods;
    HMODULE hMods[512]{};
    DWORD cbNeeded = 0;
    if (EnumProcessModules(GetCurrentProcess(), hMods, sizeof(hMods), &cbNeeded)) {
        const size_t count = std::min<size_t>(512, cbNeeded / sizeof(HMODULE));
        for (size_t i = 0; i < count; ++i) {
            wchar_t mpath[MAX_PATH + 1]{};
            const DWORD len = GetModuleFileNameExW(GetCurrentProcess(), hMods[i], mpath, MAX_PATH);
            if (len > 0) {
                int n = WideCharToMultiByte(CP_UTF8, 0, mpath, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
                std::string u(static_cast<size_t>(std::max(0, n)), '\0');
                if (n > 0) WideCharToMultiByte(CP_UTF8, 0, mpath, static_cast<int>(len), u.data(), n, nullptr, nullptr);
                char line[640];
                std::snprintf(line, sizeof(line), "0x%llX  %s",
                              static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hMods[i])),
                              u.c_str());
                mods.emplace_back(line);
            }
        }
    }
    return mods;
}

std::vector<std::string> capture_backtraces() {
    std::vector<std::string> frames;
    void* addrs[48]{};
    const USHORT n = CaptureStackBackTrace(0, 48, addrs, nullptr);
    for (USHORT i = 0; i < n; ++i) {
        const uintptr_t p = reinterpret_cast<uintptr_t>(addrs[i]);
        char buf[640];
        std::snprintf(buf, sizeof(buf), "#%02u  0x%016llX  [%s]",
                      static_cast<unsigned>(i),
                      static_cast<unsigned long long>(p),
                      module_name_for_address(p).c_str());
        frames.emplace_back(buf);
    }
    return frames;
}

LONG WINAPI expstrap_vectored_handler(PEXCEPTION_POINTERS ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!is_hardware_fault_code(code)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    // If inside a SafeNative::invoke scope on this thread, recover immediately via longjmp!
    if (tl_in_safe_native_scope) {
        tl_caught_code = static_cast<uint32_t>(code);
        tl_caught_addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
        tl_in_safe_native_scope = false;
        std::longjmp(tl_safe_jmp_buf, 1);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI expstrap_unhandled_filter(PEXCEPTION_POINTERS ep) {
    CrashReportInfo info;
    if (ep && ep->ExceptionRecord) {
        info.fault_code = static_cast<uint32_t>(ep->ExceptionRecord->ExceptionCode);
        info.fault_address  = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
        info.fault_module   = module_name_for_address(info.fault_address);
    }
    info.summary = "Unhandled Win32 hardware/SEH exception";
    info.loaded_modules = enumerate_loaded_modules();
    info.stack_frames   = capture_backtraces();

    CrashCoordinator::instance().handle_unhandled_crash(info);
    return EXCEPTION_EXECUTE_HANDLER;
}

#else

void posix_sigsegv_handler(int sig, siginfo_t* si, void*) {
    if (tl_in_safe_native_scope) {
        tl_caught_code = (sig == SIGSEGV || sig == SIGBUS) ? 0xC0000005u : static_cast<uint32_t>(sig);
        tl_caught_addr = si ? reinterpret_cast<uintptr_t>(si->si_addr) : 0;
        tl_in_safe_native_scope = false;
        std::longjmp(tl_safe_jmp_buf, 1);
    }
    std::_Exit(128 + sig);
}

void ensure_posix_signal_installed() {
    static std::once_flag once;
    std::call_once(once, []() {
        struct sigaction sa{};
        sa.sa_sigaction = &posix_sigsegv_handler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigaction(SIGSEGV, &sa, nullptr);
        sigaction(SIGBUS, &sa, nullptr);
        sigaction(SIGFPE, &sa, nullptr);
    });
}

#endif

} // namespace

// ---------------------------------------------------------------------------
// CrashCoordinator
// ---------------------------------------------------------------------------

CrashCoordinator& CrashCoordinator::instance() noexcept {
    static CrashCoordinator inst;
    return inst;
}

std::wstring CrashCoordinator::canonical_dialog_title_wide() {
    // Explicit UTF-16 code unit U+2014 EM DASH so compiler source-charset misconfiguration can NEVER produce CP1252 mojibake
    std::wstring t = L"expstrap ";
    t.push_back(static_cast<wchar_t>(0x2014));
    t += L" Unexpected Error";
    return t;
}

std::string CrashCoordinator::canonical_dialog_title_utf8() {
    // Explicit UTF-8 bytes E2 80 94 for U+2014 EM DASH
    return std::string("expstrap \xE2\x80\x94 Unexpected Error");
}

void CrashCoordinator::configure(std::filesystem::path logs_dir, bool headless_or_test_mode) {
    std::lock_guard<std::mutex> lk(ring_mutex_);
    logs_dir_      = std::move(logs_dir);
    headless_mode_ = headless_or_test_mode;
    if (recent_ring_.empty()) {
        recent_ring_.resize(kMaxRingLines);
    }
}

void CrashCoordinator::set_ui_dialog_callback(std::function<void(const HandledCrashOutcome&)> cb) {
    std::lock_guard<std::mutex> lk(ring_mutex_);
    dialog_cb_ = std::move(cb);
}

void CrashCoordinator::record_log_line(std::string_view line) {
    std::lock_guard<std::mutex> lk(ring_mutex_);
    if (recent_ring_.empty()) {
        recent_ring_.resize(kMaxRingLines);
    }
    recent_ring_[ring_write_pos_] = std::string(line);
    ring_write_pos_ = (ring_write_pos_ + 1) % kMaxRingLines;
    if (ring_write_pos_ == 0) {
        ring_wrapped_ = true;
    }
}

std::vector<std::string> CrashCoordinator::snapshot_recent_logs() const {
    std::lock_guard<std::mutex> lk(ring_mutex_);
    std::vector<std::string> out;
    if (recent_ring_.empty()) return out;
    if (!ring_wrapped_) {
        out.assign(recent_ring_.begin(), recent_ring_.begin() + static_cast<ptrdiff_t>(ring_write_pos_));
    } else {
        out.reserve(kMaxRingLines);
        for (size_t i = 0; i < kMaxRingLines; ++i) {
            out.push_back(recent_ring_[(ring_write_pos_ + i) % kMaxRingLines]);
        }
    }
    return out;
}

void CrashCoordinator::reset_latch_for_testing() noexcept {
    crash_latch_.store(0);
    reentrant_suppressed_.store(0);
}

void CrashCoordinator::install_process_handlers() {
#if defined(_WIN32)
    static PVOID veh_handle = nullptr;
    if (!veh_handle) {
        veh_handle = AddVectoredExceptionHandler(1, &expstrap_vectored_handler);
    }
    SetUnhandledExceptionFilter(&expstrap_unhandled_filter);
#else
    ensure_posix_signal_installed();
#endif

    std::set_terminate([]() {
        CrashReportInfo info;
        info.fault_code = 0xE06D7363u; // C++ exception
        info.summary = "std::terminate invoked (unhandled C++ exception)";
        if (auto ep = std::current_exception()) {
            try {
                std::rethrow_exception(ep);
            } catch (const std::exception& ex) {
                info.summary = std::string("Unhandled C++ exception: ") + ex.what();
            } catch (...) {
                info.summary = "Unhandled non-std C++ exception";
            }
        }
        CrashCoordinator::instance().handle_unhandled_crash(info);
        std::_Exit(1);
    });
}

std::filesystem::path CrashCoordinator::write_crash_file(const CrashReportInfo& info) const {
    std::error_code ec;
    std::filesystem::path target_dir = logs_dir_;
    if (target_dir.empty()) {
        target_dir = std::filesystem::temp_directory_path(ec) / "expstrap-crash-logs";
    }
    std::filesystem::create_directories(target_dir, ec);

    const std::string stamp = timestamp_compact_utc();
    std::filesystem::path fpath = target_dir / ("crash-" + stamp + ".log");
    int suffix = 1;
    while (std::filesystem::exists(fpath, ec) && suffix < 100) {
        fpath = target_dir / ("crash-" + stamp + "-" + std::to_string(suffix++) + ".log");
    }

    std::ofstream ofs(fpath, std::ios::binary | std::ios::trunc);
    if (!ofs) return fpath;

    char hdr[512];
    std::snprintf(hdr, sizeof(hdr),
                  "================================================================================\n"
                  "expstrap 0.0.2-alpha Crash Report\n"
                  "Timestamp (UTC) : %s\n"
                  "Exception Code  : 0x%08X\n"
                  "Fault Address   : 0x%016llX\n"
                  "Fault Module    : %s\n"
                  "Summary         : %s\n"
                  "================================================================================\n\n",
                  stamp.c_str(),
                  info.fault_code,
                  static_cast<unsigned long long>(info.fault_address),
                  info.fault_module.empty() ? "(n/a)" : info.fault_module.c_str(),
                  info.summary.c_str());
    ofs << hdr;

    ofs << "--- Stack Trace ---\n";
    if (info.stack_frames.empty()) {
        ofs << "  (no native stack frames captured)\n";
    } else {
        for (const auto& f : info.stack_frames) ofs << "  " << f << "\n";
    }

    ofs << "\n--- Loaded Modules (" << info.loaded_modules.size() << ") ---\n";
    for (const auto& m : info.loaded_modules) ofs << "  " << m << "\n";

    const auto recent = snapshot_recent_logs();
    ofs << "\n--- Last " << recent.size() << " Application Log Lines ---\n";
    for (const auto& l : recent) ofs << "  " << l << "\n";

    ofs << "\n--- Environment ---\n";
#if defined(_WIN32)
  #if defined(_M_ARM64) || defined(__aarch64__)
    ofs << "  Platform: Windows ARM64\n";
  #else
    ofs << "  Platform: Windows x64\n";
  #endif
#else
    ofs << "  Platform: Host Test Runner\n";
#endif
    ofs.flush();
    return fpath;
}

HandledCrashOutcome CrashCoordinator::handle_unhandled_crash(const CrashReportInfo& info) {
    HandledCrashOutcome out;
    out.dialog_title = canonical_dialog_title_wide();

    // Atomic compare-exchange latch: ONLY the first crash thread wins!
    int expected = 0;
    if (!crash_latch_.compare_exchange_strong(expected, 1)) {
        reentrant_suppressed_.fetch_add(1);
        out.handled_first_time = false;
        return out;
    }

    out.handled_first_time = true;
    try {
        out.crash_log_path = write_crash_file(info);
        char body[1024];
        std::snprintf(body, sizeof(body),
                      "expstrap encountered an unexpected error (0x%08X).\n"
                      "%s\n\n"
                      "Crash log written to:\n%s\n\n"
                      "Press [Yes] to Restart expstrap, [No] to Open Logs Folder, or [Cancel] to Exit.",
                      info.fault_code,
                      info.summary.c_str(),
                      PathUtils::to_utf8(out.crash_log_path).c_str());
        out.dialog_body_utf8 = body;

        std::function<void(const HandledCrashOutcome&)> cb_copy;
        bool headless = false;
        {
            std::lock_guard<std::mutex> lk(ring_mutex_);
            cb_copy  = dialog_cb_;
            headless = headless_mode_;
        }

        if (cb_copy) {
            cb_copy(out);
        } else if (!headless) {
#if defined(_WIN32)
            const int wlen = MultiByteToWideChar(CP_UTF8, 0, out.dialog_body_utf8.c_str(), -1, nullptr, 0);
            std::wstring wbody(static_cast<size_t>(std::max(1, wlen)), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, out.dialog_body_utf8.c_str(), -1, wbody.data(), wlen);

            const int choice = MessageBoxW(
                nullptr,
                wbody.c_str(),
                out.dialog_title.c_str(),
                MB_YESNOCANCEL | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
            if (choice == IDYES) {
                wchar_t self_exe[32768]{};
                if (GetModuleFileNameW(nullptr, self_exe, 32768) > 0) {
                    ShellExecuteW(nullptr, L"open", self_exe, nullptr, nullptr, SW_SHOWNORMAL);
                }
            } else if (choice == IDNO) {
                const std::wstring wdir = out.crash_log_path.parent_path().wstring();
                ShellExecuteW(nullptr, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
#endif
        }
    } catch (...) {
        // Fallback FailFast if crash writer itself faults
#if defined(_WIN32)
        TerminateProcess(GetCurrentProcess(), 0xC0000409u);
#else
        std::_Exit(2);
#endif
    }

    return out;
}

// ---------------------------------------------------------------------------
// SafeNative
// ---------------------------------------------------------------------------

void SafeNative::invoke_or_throw(std::string_view context_name, const std::function<void()>& fn) {
#if defined(_WIN32)
    CrashCoordinator::instance().install_process_handlers();
#else
    ensure_posix_signal_installed();
#endif

    const bool prev = tl_in_safe_native_scope;
    tl_in_safe_native_scope = true;
    tl_caught_code = 0;
    tl_caught_addr = 0;

    if (setjmp(tl_safe_jmp_buf) == 0) {
        try {
            fn();
            tl_in_safe_native_scope = prev;
        } catch (...) {
            tl_in_safe_native_scope = prev;
            throw;
        }
    } else {
        tl_in_safe_native_scope = prev;
        throw NativeCrashException(tl_caught_code, tl_caught_addr, std::string(context_name));
    }
}

bool SafeNative::try_invoke(
    std::string_view context_name,
    const std::function<void()>& fn,
    std::string* error_out) noexcept {
    try {
        invoke_or_throw(context_name, fn);
        return true;
    } catch (const std::exception& ex) {
        if (error_out) *error_out = ex.what();
        CrashCoordinator::instance().record_log_line(std::string("[WARN][SafeNative] ") + ex.what());
        return false;
    } catch (...) {
        if (error_out) *error_out = "Unknown native exception in " + std::string(context_name);
        return false;
    }
}

#if defined(_MSC_VER)
  #pragma optimize("", off)
#endif
void SafeNative::trigger_intentional_access_violation_for_test() {
    volatile int* bad_ptr = reinterpret_cast<volatile int*>(static_cast<uintptr_t>(0xDEAD0000u));
    *bad_ptr = 42;
}
#if defined(_MSC_VER)
  #pragma optimize("", on)
#endif

} // namespace expstrap::core::crash
