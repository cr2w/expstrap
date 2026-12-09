/// @file Program.cpp
/// @brief Entry point for `expstrap.exe` (`0.0.7`).
///        Installs atomic single-instance crash coordinator (`crash-YYYYMMDD-HHMMSS.log`, zero mojibake,
///        Open Folder & Restart actions), handles `--ifeo-shim` (`DEBUG_ONLY_THIS_PROCESS` bypass!),
///        `--apply-ifeo` / `--remove-ifeo` elevated helpers, initializes COM STA + portable data dir,
///        supports `--headless-smoke-test` for CI verification, measures cold startup time, and opens to Home.
///        EXPERIMENTAL (§5): `--picker-mode` runs the expstrap-native Open/Save picker for intercepted
///        system dialogs; `--picker-hook` runs a hook-only background process for intercepting dialogs
///        while expstrap itself is not open.

#include "Services/PortableEnvironment.hpp"
#include "Shell/WinUtils.hpp"
#include "Shell/FilePickerInterceptor.hpp"
#include "Shell/FileDialogInjection.hpp"
#include "ViewModels/ExplorerState.hpp"
#include "Views/MainWindow.hpp"
#include "Views/FilePickerWindow.hpp"
#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/Integration/ExplorerReplacement.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/Json.hpp"
#include "Expstrap/Core/FileOperations.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
  #include <windows.h>
  #include <objbase.h>
  #include <shellapi.h>
  #include <commctrl.h>
  #ifdef exception_code
    #undef exception_code
  #endif
  #if defined(_MSC_VER)
    #pragma comment(linker, "/SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup")
  #endif
#endif

namespace {

int run_headless_smoke_test() {
    const auto t0 = std::chrono::steady_clock::now();
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_smoke_portable";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);

    expstrap::services::PortableEnvironment env(tmp);
    env.initialize();

    if (env.themes().size() < 14) return 2;
    if (env.context_menu().items.size() < 4) return 3;

    expstrap::vm::MainViewModel vm(env, nullptr);
    vm.initialize_startup("shell:Home");
    vm.new_tab("shell:Home");
    vm.set_overlay(expstrap::vm::ActiveOverlay::CommandPalette);
    vm.palette_query() = "ember";
    vm.update_palette_results();
    if (vm.palette_results().empty()) return 4;
    vm.execute_command_by_id("theme:ember");
    if (env.active_theme().id != "ember") return 5;

    // Verify Settings window & Multi-Rename model in smoke test
    vm.open_settings(1);
    if (vm.active_overlay() != expstrap::vm::ActiveOverlay::SettingsWindow) return 6;
    vm.set_overlay(expstrap::vm::ActiveOverlay::None);

    vm.persist_session();
    std::filesystem::remove_all(tmp, ec);

    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("expstrap headless smoke test passed in %.2f ms\n", ms);
    return 0;
}

#if defined(_WIN32)
void show_single_crash_dialog(const std::filesystem::path& crash_log_path, std::string_view summary) {
    // §0.2: Guaranteed single-instance dialog (CrashCoordinator latch already acquired!)
    // Exact UTF-16 escape L"\u2014" prevents any CP1252 source-encoding mojibake.
    const std::wstring title = expstrap::core::crash::CrashCoordinator::canonical_dialog_title_wide();

    std::string body = "expstrap encountered an unexpected error and saved a diagnostic report:\n\n";
    body += expstrap::core::PathUtils::to_utf8(crash_log_path);
    body += "\n\n";
    body += std::string(summary);
    body += "\n\nYes = Restart expstrap   |   No = Open Logs Folder   |   Cancel = Close";

    const int choice = MessageBoxW(
        nullptr,
        expstrap::win::utf8_to_wide(body).c_str(),
        title.c_str(),
        MB_YESNOCANCEL | MB_ICONERROR | MB_SETFOREGROUND);

    if (choice == IDYES) {
        wchar_t self_exe[4096]{};
        if (GetModuleFileNameW(nullptr, self_exe, 4096) > 0) {
            ShellExecuteW(nullptr, L"open", self_exe, nullptr, nullptr, SW_SHOWNORMAL);
        }
    } else if (choice == IDNO) {
        const std::wstring logs_dir = crash_log_path.parent_path().wstring();
        ShellExecuteW(nullptr, L"open", logs_dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}
#endif

#if defined(_WIN32)
void launch_real_explorer_bypassing_ifeo(const std::vector<std::string>& forward_args) {
    wchar_t win_dir[MAX_PATH]{};
    const UINT wlen = GetWindowsDirectoryW(win_dir, MAX_PATH);
    std::wstring real_exp = (wlen > 0 && wlen < MAX_PATH)
        ? (std::wstring(win_dir) + L"\\explorer.exe")
        : L"C:\\Windows\\explorer.exe";

    std::wstring cmd_line = L"\"" + real_exp + L"\"";
    for (const auto& a : forward_args) {
        cmd_line += L" \"" + expstrap::win::utf8_to_wide(a) + L"\"";
    }
    std::vector<wchar_t> mutable_cmd(cmd_line.begin(), cmd_line.end());
    mutable_cmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // CRITICAL: Creating a process with `DEBUG_ONLY_THIS_PROCESS` instructs the NT kernel (`NtCreateUserProcess`)
    // NOT to recursively invoke the IFEO `Debugger` value on `explorer.exe`, then `DebugSetProcessKillOnExit(FALSE)`
    // + `DebugActiveProcessStop` immediately detaches so real `explorer.exe` runs freely!
    if (CreateProcessW(real_exp.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE,
                       DEBUG_ONLY_THIS_PROCESS, nullptr, nullptr, &si, &pi)) {
        DebugSetProcessKillOnExit(FALSE);
        DebugActiveProcessStop(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}
#endif

#if defined(_WIN32)
/// Ctrl+C / break / close handler for `--fdt-hook`: drops the global expstrap-fdt.dll hook, then exits.
BOOL WINAPI fdt_hook_ctrl_handler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        expstrap::shell::FileDialogInjection::instance().unregister_hook();
        ExitProcess(0);
    }
    return FALSE;
}

/// Ctrl+C / break / close handler for `--picker-hook`: restores hidden intercepted dialogs, then exits.
BOOL WINAPI picker_hook_ctrl_handler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        expstrap::shell::FilePickerInterceptor::instance().stop();
        ExitProcess(0);
    }
    return FALSE;
}
#endif

// Process-lifetime holder for the single-instance mutex (released on exit), and the
// cross-process "activate your window" message used by the handoff.
#if defined(_WIN32)
static HANDLE g_single_instance_mutex = nullptr;
static constexpr UINT WM_EXPSTRAP_ACTIVATE_EXISTING = WM_APP + 45;
#endif

int app_main(const std::vector<std::string>& args, int cmd_show) {
    const auto boot_start = std::chrono::steady_clock::now();

    // §5 EXPERIMENTAL: --picker-mode renders the expstrap-native Open/Save picker for a dialog
    // intercepted by FilePickerInterceptor. Standalone: no portable-env init, no D2D, just a small
    // Win32 ListView window that writes the result back into the intercepted dialog and presses its default button.
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] != "--picker-mode") continue;
        expstrap::views::FilePickerOptions picker;
        for (size_t j = 1; j < args.size(); ++j) {
            const auto& a = args[j];
            if (a == "--mode=save") picker.kind = expstrap::shell::FileDialogKind::Save;
            else if (a == "--mode=open") picker.kind = expstrap::shell::FileDialogKind::Open;
            else if (a.rfind("--parent-hwnd=", 0) == 0) picker.parent_hwnd = std::strtoull(a.c_str() + 14, nullptr, 10);
            else if (a.rfind("--origin=", 0) == 0) {
                int x = -1, y = -1, w = 0, h = 0;
                if (std::sscanf(a.c_str() + 9, "%d,%d,%d,%d", &x, &y, &w, &h) == 4) {
                    picker.origin_x = x; picker.origin_y = y; picker.width = w; picker.height = h;
                }
            } else if (a.rfind("--initial-dir=", 0) == 0) picker.initial_dir = a.substr(14);
            else if (a.rfind("--filter=", 0) == 0) picker.filter_text = a.substr(9);
            else if (a.rfind("--filter-list=", 0) == 0) picker.filter_list = a.substr(14);
            else if (a.rfind("--filter-index=", 0) == 0) picker.filter_index = std::atoi(a.c_str() + 15);
            else if (a.rfind("--default-name=", 0) == 0) picker.default_name = a.substr(15);
            else if (a.rfind("--title=", 0) == 0) picker.title = a.substr(8);
        }
        return expstrap::views::run_file_picker_window(picker);
    }

    // §5 EXPERIMENTAL (Method 2): --fdt-pipe=<handle> renders the expstrap-native picker and reports the
    // result back over an inherited pipe (the protocol spoken by the injected expstrap-fdt.dll) instead of
    // writing back into a hidden native dialog. Standalone: no portable-env init, no D2D. The injector
    // reads until pipe EOF, so the exit code only signals "delivered" (42) or "cancelled" (43).
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i].rfind("--fdt-pipe=", 0) != 0) continue;
        expstrap::views::FilePickerOptions picker;
        for (size_t j = 1; j < args.size(); ++j) {
            const auto& a = args[j];
            if (a.rfind("--fdt-pipe=", 0) == 0) picker.pipe_handle = std::strtoull(a.c_str() + 11, nullptr, 10);
            else if (a == "--mode=save") picker.kind = expstrap::shell::FileDialogKind::Save;
            else if (a == "--mode=open") picker.kind = expstrap::shell::FileDialogKind::Open;
            else if (a.rfind("--parent-hwnd=", 0) == 0) picker.parent_hwnd = std::strtoull(a.c_str() + 14, nullptr, 10);
            else if (a.rfind("--initial-dir=", 0) == 0) picker.initial_dir = a.substr(14);
            else if (a.rfind("--filter=", 0) == 0) picker.filter_text = a.substr(9);
            else if (a.rfind("--filter-list=", 0) == 0) picker.filter_list = a.substr(14);
            else if (a.rfind("--filter-index=", 0) == 0) picker.filter_index = std::atoi(a.c_str() + 15);
            else if (a.rfind("--default-name=", 0) == 0) picker.default_name = a.substr(15);
            else if (a.rfind("--title=", 0) == 0) picker.title = a.substr(8);
        }
        if (picker.pipe_handle == 0) return 2;
        return expstrap::views::run_file_picker_window(picker);
    }

    // §5 EXPERIMENTAL: --picker-hook runs a hook-only background process that intercepts system file
    // dialogs until killed (Ctrl+C / task kill). Useful when expstrap's main window is not open.
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--picker-hook") {
#if defined(_WIN32)
            auto& hook = expstrap::shell::FilePickerInterceptor::instance();
            // Ctrl+C / window close must restore any still-hidden intercepted dialogs before exit.
            SetConsoleCtrlHandler(&picker_hook_ctrl_handler, TRUE);
            hook.sync_with_settings(true, "open-and-save");
            if (!hook.is_running()) {
                std::fprintf(stderr, "expstrap --picker-hook: failed to install the WinEventHook (another owner already running?)\n");
                return 2;
            }
            std::fprintf(stdout, "expstrap --picker-hook: intercepting Open/Save dialogs. Ctrl+C to stop.\n");
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {}
            hook.stop();
            return static_cast<int>(msg.wParam);
#else
            std::fprintf(stderr, "expstrap --picker-hook is only supported on Windows\n");
            return 2;
#endif
        }
    }

    // §5 EXPERIMENTAL (Method 2): --fdt-hook keeps the global expstrap-fdt.dll WH_GETMESSAGE hook alive
    // for as long as this background process runs (Ctrl+C / task kill to stop). Use this instead of the
    // main expstrap window when the injection picker should work while expstrap itself is closed.
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--fdt-hook") {
#if defined(_WIN32)
            auto& host = expstrap::shell::FileDialogInjection::instance();
            SetConsoleCtrlHandler(&fdt_hook_ctrl_handler, TRUE);
            if (!host.sync_with_settings(true)) {
                std::fprintf(stderr, "expstrap --fdt-hook: %s\n", host.last_error().c_str());
                return 2;
            }
            std::fprintf(stdout, "expstrap --fdt-hook: injection file-dialog interception active. Ctrl+C to stop.\n");
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {}
            host.unregister_hook();
            return static_cast<int>(msg.wParam);
#else
            std::fprintf(stderr, "expstrap --fdt-hook is only supported on Windows\n");
            return 2;
#endif
        }
    }

    std::string ifeo_parsed_folder;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& a = args[i];
        if (a == "--headless-smoke-test") {
            return run_headless_smoke_test();
        }
        if (a == "--version" || a == "-v") {
            std::printf("expstrap 0.0.7\n");
            return 0;
        }
        if (a == "--file-op-elevated") {
            // §9 (v0.0.6): elevated helper for "Retry as administrator" on failed file operations.
            // Reads a one-shot JSON spec (%TEMP%\expstrap-elev-*.json) with operation/sources/destination,
            // performs the operation with the plain filesystem backend (no shell COM, no progress UI),
            // deletes the spec, exits 0 on success and 1 on any failure.
            std::string spec_path;
            for (size_t j = i + 1; j < args.size(); ++j) {
                const auto& b = args[j];
                if (b.rfind("--spec=", 0) == 0) spec_path = b.substr(7);
            }
            if (spec_path.empty()) return 2;
            std::string raw;
            {
                std::ifstream ifs(spec_path, std::ios::binary);
                if (ifs) {
                    std::ostringstream oss;
                    oss << ifs.rdbuf();
                    raw = oss.str();
                }
            }
            expstrap::core::JsonValue spec;
            int rc = 1;
            if (expstrap::core::JsonValue::parse(raw, spec) && spec.is_object()) {
                const std::string op = spec.get_string("operation", "copy");
                const std::string dest = spec.get_string("destination", "");
                std::vector<std::string> sources;
                if (spec.contains("sources")) {
                    for (const auto& item : spec.get("sources").as_array()) {
                        if (item.is_string()) sources.push_back(item.as_string());
                    }
                }
                if (!sources.empty()) {
                    expstrap::core::StdFsFileOperationBackend backend;
                    expstrap::core::FileOperationCoordinator coordinator(backend);
                    expstrap::core::FileOpResult res;
                    if (op == "delete") {
                        // Recycle-bin delete can only be done through the shell — never silently
                        // upgrade to permanent removal. (UAC elevation is the same user, so the bin works.)
#if defined(_WIN32)
                        std::wstring buf;
                        for (const auto& src : sources) {
                            buf += expstrap::win::utf8_to_wide(src);
                            buf += L'\0';
                        }
                        buf += L'\0';
                        SHFILEOPSTRUCTW sh{};
                        sh.wFunc  = FO_DELETE;
                        sh.pFrom  = buf.c_str();
                        sh.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
                        const int r = SHFileOperationW(&sh);
                        rc = (r == 0 && !sh.fAnyOperationsAborted) ? 0 : 1;
#else
                        rc = 1;
#endif
                    } else if (op == "delete_permanent") {
                        res = coordinator.delete_items(sources, /*recycle_bin=*/false, nullptr);
                        rc = res.success ? 0 : 1;
                    } else if (op == "move") {
                        res = coordinator.move_items(sources, dest, expstrap::core::ConflictResolution::RenameWithSuffix, nullptr);
                        rc = res.success ? 0 : 1;
                    } else {
                        res = coordinator.copy_items(sources, dest, expstrap::core::ConflictResolution::RenameWithSuffix, nullptr);
                        rc = res.success ? 0 : 1;
                    }
                }
            }
            std::error_code ec;
            std::filesystem::remove(spec_path, ec);
            return rc;
        }
        if (a == "--apply-ifeo" || a == "--remove-ifeo") {
            const std::string self_exe = expstrap::core::PathUtils::to_utf8(
                expstrap::win::executable_directory() / "expstrap.exe");
            expstrap::core::integration::ExplorerReplacementManager mgr;
            std::string err;
            return mgr.apply_system_wide_ifeo_redirect(self_exe, a == "--apply-ifeo", &err) ? 0 : 1;
        }
        if (a == "--ifeo-shim") {
            // §2.8: Advanced IFEO Explorer shim:
            // `args[i + 1]` is the target image path (`C:\Windows\explorer.exe`), followed by explorer's arguments.
            // Pass desktop shell startup, `/factory,...` COM activations, and `::{CLSID}` special views to real
            // `explorer.exe` via `DEBUG_ONLY_THIS_PROCESS` bypass; open folder/file/select targets in `expstrap`!
            std::vector<std::string> exp_args;
            for (size_t j = i + 2; j < args.size(); ++j) {
                exp_args.push_back(args[j]);
            }

            bool pass_to_real_explorer = exp_args.empty();
            for (const auto& tok : exp_args) {
                if (tok.rfind("/factory", 0) == 0 || tok.rfind("-factory", 0) == 0 ||
                    tok.rfind("/idlist", 0) == 0  || tok.find("::{") != std::string::npos) {
                    pass_to_real_explorer = true;
                    break;
                }
            }

            if (!pass_to_real_explorer) {
                for (const auto& tok : exp_args) {
                    if (tok.rfind("/select,", 0) == 0 && tok.size() > 8) {
                        ifeo_parsed_folder = expstrap::core::PathUtils::parent_path(tok.substr(8));
                        break;
                    }
                    if (tok.rfind("/root,", 0) == 0 && tok.size() > 6) {
                        ifeo_parsed_folder = tok.substr(6);
                        break;
                    }
                    if (tok == "/e" || tok == "/n" || tok == "," || (!tok.empty() && (tok[0] == '/' || tok[0] == '-'))) {
                        continue;
                    }
                    ifeo_parsed_folder = tok;
                    break;
                }
                if (ifeo_parsed_folder.empty()) {
                    ifeo_parsed_folder = "shell:Home";
                }
            } else {
#if defined(_WIN32)
                launch_real_explorer_bypassing_ifeo(exp_args);
#endif
                return 0;
            }
            break;
        }
    }

#if defined(_WIN32)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
#endif

    int exit_code = 0;
    try {
        expstrap::services::PortableEnvironment env;
        env.initialize();

        auto& crash_coord = expstrap::core::crash::CrashCoordinator::instance();
        crash_coord.configure(env.logs_dir(), false);
        crash_coord.set_ui_dialog_callback([](const expstrap::core::crash::HandledCrashOutcome& outcome) {
#if defined(_WIN32)
            if (outcome.handled_first_time) {
                show_single_crash_dialog(outcome.crash_log_path, outcome.dialog_body_utf8);
            }
#else
            (void)outcome;
#endif
        });
        crash_coord.install_process_handlers();

#if defined(_WIN32)
        // §13 (v0.0.6): after an in-app update the self-updater script swaps binaries and relaunches;
        // sweep any leftovers from that run (partial zip, extracted payload, stale .cmd) — this process
        // IS the freshly updated build, so nothing else is writing to that folder anymore.
        {
            std::error_code ec;
            const auto upd_dir = std::filesystem::temp_directory_path() / "expstrap-update";
            if (std::filesystem::exists(upd_dir, ec)) {
                for (const auto& entry : std::filesystem::directory_iterator(upd_dir, ec)) {
                    std::filesystem::remove_all(entry.path(), ec);
                }
                std::filesystem::remove(upd_dir, ec);
            }
        }
#endif

#if defined(_WIN32)
    // §3.10: Single-instance handoff — when another expstrap is already running, forward the
    // requested start folder to its main window and exit instead of spawning a duplicate
    // (every IFEO-shimmed explorer.exe launch would otherwise stack a new tray icon).
    {
        std::string si_folder = ifeo_parsed_folder;
        if (si_folder.empty()) {
            for (size_t i = 1; i < args.size(); ++i) {
                if (args[i] == "--ifeo-shim") break;
                if (!args[i].empty() && args[i][0] != '-') { si_folder = args[i]; break; }
            }
        }
        HANDLE mutex = nullptr;
        if (env.settings().single_instance) {
            mutex = CreateMutexW(nullptr, FALSE, L"Local\\ExpstrapSingleInstance");
        }
        if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            // Another instance owns the tray — find its main window (it may still be starting up).
            HWND target = nullptr;
            for (int attempt = 0; attempt < 60 && !target; ++attempt) {
                target = FindWindowW(L"ExpstrapMainWindowClass", nullptr);
                if (!target) Sleep(50);
            }
            if (target) {
                if (!si_folder.empty()) {
                    const std::wstring w = expstrap::win::utf8_to_wide(si_folder);
                    COPYDATASTRUCT cds{};
                    cds.dwData = 0x45585346u; // 'EXSF'
                    cds.cbData = static_cast<DWORD>((w.size() + 1) * sizeof(wchar_t));
                    cds.lpData = const_cast<wchar_t*>(w.c_str());
                    DWORD_PTR ignored = 0;
                    SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                        SMTO_ABORTIFHUNG, 3000, &ignored);
                } else {
                    PostMessageW(target, WM_EXPSTRAP_ACTIVATE_EXISTING, 0, 0);
                }
                CloseHandle(mutex);
                return 0; // never reached a full boot — the existing window owns the tray
            }
            CloseHandle(mutex);
        }
        // First instance (or the other one vanished mid-handoff): keep the mutex for the process lifetime.
        if (mutex) g_single_instance_mutex = mutex;
    }
#endif

        std::string initial_folder = ifeo_parsed_folder;
        if (initial_folder.empty()) {
            for (size_t i = 1; i < args.size(); ++i) {
                if (args[i] == "--ifeo-shim") break;
                if (!args[i].empty() && args[i][0] != '-') {
                    initial_folder = args[i];
                    break;
                }
            }
        }

        expstrap::vm::MainViewModel vm(env, nullptr);
        vm.initialize_startup(initial_folder);

        expstrap::views::MainWindow win(vm);
        double window_ms = 0.0;
        if (!win.create_and_show(cmd_show, &window_ms)) {
            env.logger().log("ERROR", "Startup", "Failed creating main Direct2D window");
            exit_code = 1;
        } else {
            const double total_cold_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - boot_start).count();
            char perf_msg[128];
            std::snprintf(perf_msg, sizeof(perf_msg),
                          "Cold start to interactive Home page: %.2f ms (window init %.2f ms)",
                          total_cold_ms, window_ms);
            env.logger().log("INFO", "StartupPerf", perf_msg);
            vm.set_status_message(perf_msg);

            exit_code = win.run_message_loop();
        }
    } catch (const std::exception& ex) {
        expstrap::core::crash::CrashReportInfo info;
        info.fault_code = 0xE06D7363u;
        info.summary = std::string("Unhandled C++ exception: ") + ex.what();
        expstrap::core::crash::CrashCoordinator::instance().handle_unhandled_crash(info);
        exit_code = 1;
    }

#if defined(_WIN32)
    CoUninitialize();
#endif
    return exit_code;
}

} // namespace

#if defined(_WIN32)
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int cmd_show) {
    int argc = 0;
    std::vector<std::string> args;
    if (LPWSTR* argv_w = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 0; i < argc; ++i) {
            args.push_back(expstrap::win::wide_to_utf8(argv_w[i]));
        }
        LocalFree(argv_w);
    }
    return app_main(args, cmd_show);
}
#else
int main(int argc, char** argv) {
    std::vector<std::string> args(argv, argv + argc);
    return app_main(args, 1);
}
#endif
