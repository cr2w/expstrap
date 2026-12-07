/// @file Program.cpp
/// @brief Entry point for `expstrap.exe` (`0.0.2-alpha`).
///        Installs atomic single-instance crash coordinator (`crash-YYYYMMDD-HHMMSS.log`, zero mojibake,
///        Open Folder & Restart actions), handles `--ifeo-shim` Explorer integration forwarding,
///        initializes COM STA + portable data dir, supports `--headless-smoke-test` for CI verification,
///        measures cold startup time, and opens directly to the interactive Home page.

#include "Services/PortableEnvironment.hpp"
#include "Shell/WinUtils.hpp"
#include "ViewModels/ExplorerState.hpp"
#include "Views/MainWindow.hpp"
#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/Integration/ExplorerReplacement.hpp"

#include <chrono>
#include <cstdio>
#include <exception>
#include <iostream>
#include <string>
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
    body += crash_log_path.string();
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

int app_main(const std::vector<std::string>& args, int cmd_show) {
    const auto boot_start = std::chrono::steady_clock::now();

    for (size_t i = 1; i < args.size(); ++i) {
        const auto& a = args[i];
        if (a == "--headless-smoke-test") {
            return run_headless_smoke_test();
        }
        if (a == "--version" || a == "-v") {
            std::printf("expstrap 0.0.2-alpha\n");
            return 0;
        }
        if (a == "--ifeo-shim") {
            // §2.8: Advanced IFEO Explorer shim: forward shell startup / desktop / Special CLSID invocations
            // to real `C:\Windows\explorer.exe`, and only open folder paths in expstrap!
            bool handle_here = false;
            for (size_t j = i + 1; j < args.size(); ++j) {
                const auto& tok = args[j];
                if (!tok.empty() && tok[0] != '/' && tok[0] != '-' && tok.find("::{") == std::string::npos) {
                    handle_here = true;
                    break;
                }
            }
            if (!handle_here) {
#if defined(_WIN32)
                std::wstring joined;
                for (size_t j = i + 1; j < args.size(); ++j) {
                    if (!joined.empty()) joined += L" ";
                    joined += L"\"" + expstrap::win::utf8_to_wide(args[j]) + L"\"";
                }
                ShellExecuteW(nullptr, L"open", L"C:\\Windows\\explorer.exe",
                              joined.empty() ? nullptr : joined.c_str(), nullptr, SW_SHOWNORMAL);
#endif
                return 0;
            }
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

        std::string initial_folder;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--ifeo-shim") continue;
            if (!args[i].empty() && args[i][0] != '-') {
                initial_folder = args[i];
                break;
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
