/// @file Program.cpp
/// @brief Entry point for `expstrap.exe` (`0.0.1-alpha`).
///        Installs crash-safe unhandled exception handler, initializes COM STA + portable data dir,
///        supports `--headless-smoke-test` for CI verification, measures cold startup time, and
///        opens directly to the interactive Home page.

#include "Services/PortableEnvironment.hpp"
#include "Shell/WinUtils.hpp"
#include "ViewModels/ExplorerState.hpp"
#include "Views/MainWindow.hpp"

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
  #if defined(_MSC_VER)
    #pragma comment(linker, "/SUBSYSTEM:WINDOWS /ENTRY:wWinMainCRTStartup")
  #endif
#endif

namespace {

expstrap::services::PortableEnvironment* g_crash_env = nullptr;

#if defined(_WIN32)
LONG WINAPI crash_safe_filter(EXCEPTION_POINTERS* ep) {
    char msg[256];
    const DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    std::snprintf(msg, sizeof(msg),
                  "Unhandled Win32 exception (0x%08lX). Details saved to expstrap/data/logs/expstrap.log.",
                  static_cast<unsigned long>(code));
    if (g_crash_env) {
        g_crash_env->logger().log("FATAL", "CrashGuard", msg);
    }
    MessageBoxW(
        nullptr,
        expstrap::win::utf8_to_wide(msg).c_str(),
        L"expstrap — Unexpected Error",
        MB_OK | MB_ICONERROR);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

int run_headless_smoke_test() {
    const auto t0 = std::chrono::steady_clock::now();
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_smoke_portable";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);

    expstrap::services::PortableEnvironment env(tmp);
    env.initialize();

    if (env.themes().size() < 13) return 2;
    if (env.context_menu().items.size() < 5) return 3;

    expstrap::vm::MainViewModel vm(env, nullptr);
    vm.initialize_startup("shell:Home");
    vm.new_tab("shell:Home");
    vm.set_overlay(expstrap::vm::ActiveOverlay::CommandPalette);
    vm.palette_query() = "ember";
    vm.update_palette_results();
    if (vm.palette_results().empty()) return 4;
    vm.execute_command_by_id("theme:expstrap-original-1");
    if (env.active_theme().id != "expstrap-original-1") return 5;

    vm.persist_session();
    std::filesystem::remove_all(tmp, ec);

    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("expstrap headless smoke test passed in %.2f ms\n", ms);
    return 0;
}

int app_main(const std::vector<std::string>& args, int cmd_show) {
    const auto boot_start = std::chrono::steady_clock::now();

    for (const auto& a : args) {
        if (a == "--headless-smoke-test") {
            return run_headless_smoke_test();
        }
        if (a == "--version" || a == "-v") {
            std::printf("expstrap 0.0.1-alpha\n");
            return 0;
        }
    }

#if defined(_WIN32)
    SetUnhandledExceptionFilter(&crash_safe_filter);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
#endif

    int exit_code = 0;
    try {
        expstrap::services::PortableEnvironment env;
        g_crash_env = &env;
        env.initialize();

        std::string initial_folder;
        for (size_t i = 1; i < args.size(); ++i) {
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
        g_crash_env = nullptr;
    } catch (const std::exception& ex) {
        const std::string msg = std::string("Unhandled C++ exception: ") + ex.what();
        if (g_crash_env) g_crash_env->logger().log("FATAL", "CrashGuard", msg);
#if defined(_WIN32)
        MessageBoxW(nullptr, expstrap::win::utf8_to_wide(msg).c_str(), L"expstrap — Error", MB_OK | MB_ICONERROR);
#endif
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
