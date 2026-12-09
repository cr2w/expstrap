#pragma once
/// @file ShellContextMenu.hpp
/// @brief Two-layer fast custom context menu engine:
///        Layer A: Real Windows shell items via `IShellFolder::GetUIObjectOf` -> `IContextMenu::QueryContextMenu`
///                 (with `HKCR\*\shell`, `Directory\shell`, `Directory\Background\shell` + `ExtendedSubCommandsKey` fallback).
///        Layer B: User-editable `contextmenu.json` + plugin-contributed items.

#include "Expstrap/Core/ContextMenuSchema.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::shell {

enum class MenuEntryOrigin {
    BuiltInStandard,
    NativeShellCom,
    RegistryStaticVerb,
    CustomUserJson,
    PluginItem,
    Separator
};

struct RgbaIconBitmap {
    int width  = 0;
    int height = 0;
    std::vector<uint8_t> bgra_pixels; // Premultiplied BGRA32 for zero-copy Direct2D bitmap upload
};

struct UnifiedMenuItem {
    std::string id;
    std::string label;
    std::string shortcut_hint;
    std::string icon_glyph;
    MenuEntryOrigin origin = MenuEntryOrigin::BuiltInStandard;
    uint32_t native_cmd_offset = 0;
    std::string registry_command_template;
    core::CustomMenuItem custom_spec;
    std::string plugin_id;
    bool is_default = false;
    bool disabled   = false;
    bool has_lazy_submenu  = false;   // §2.1: true when native HMENU has a popup child not yet expanded
    uintptr_t native_sub_hmenu = 0;   // HMENU handle inside active_session_ for lazy <40ms hover expansion
    RgbaIconBitmap icon_bitmap;
    std::vector<UnifiedMenuItem> children;
};

struct BuiltContextMenu {
    std::vector<UnifiedMenuItem> items;
    double extraction_time_ms = 0.0;
    bool shell_verbs_pending  = false; // §2.1: true when first-paint menu returned immediately and COM shell verbs will stream in
};

/// @summary Abstraction over Windows Registry reading so `HKCR` static-verb extraction can be unit-tested deterministically.
class IRegistryReader {
public:
    virtual ~IRegistryReader() = default;
    virtual std::vector<std::string> enum_subkeys(std::string_view key_path) const = 0;
    virtual std::string read_string(std::string_view key_path, std::string_view value_name) const = 0;
};

class Win32RegistryReader final : public IRegistryReader {
public:
    std::vector<std::string> enum_subkeys(std::string_view key_path) const override;
    std::string read_string(std::string_view key_path, std::string_view value_name) const override;
};

class ShellContextMenuExtractor {
public:
    ShellContextMenuExtractor();
    ~ShellContextMenuExtractor();

    /// @summary Extract static registry shell verbs (`HKCR\*\shell`, `HKCR\Directory\shell`, `HKCR\Directory\Background\shell`,
    ///          including `MUIVerb`, `Icon`, `ExtendedSubCommandsKey`, and `DelegateExecute`).
    static std::vector<UnifiedMenuItem> extract_registry_verbs(
        const core::MenuTargetContext& ctx,
        const IRegistryReader& reg);

    /// @summary Pre-warm `HKCR` static verbs (`*`, `Directory`, `Directory\Background`) in background so right-click is < 5 ms!
    void prewarm_common_verbs_async();

    /// @summary Ultra-fast first-paint menu (< 5 ms): built-in actions + pre-cached registry verbs + `contextmenu.json` + plugins.
    BuiltContextMenu build_fast_first_paint_menu(
        const core::MenuTargetContext& ctx,
        const core::ContextMenuConfig& custom_cfg,
        bool include_native_shell_extensions,
        const std::vector<UnifiedMenuItem>& plugin_items = {});

    /// @summary Lazily expand a native `IContextMenu` popup child on hover (< 40 ms §2.1).
    bool expand_lazy_submenu(UnifiedMenuItem& parent_item);

    /// @summary Build complete two-layer menu (Layer A native `IContextMenu` / registry + Layer B `contextmenu.json` + plugins).
    BuiltContextMenu build_menu(
        void* owner_hwnd,
        const core::MenuTargetContext& ctx,
        const core::ContextMenuConfig& custom_cfg,
        bool include_native_shell_extensions,
        const std::vector<UnifiedMenuItem>& plugin_items = {},
        bool pin_target_is_pinned = false);   // §18: label reflects pinned state for folders

    /// @summary Invoke a native `IContextMenu` item from the most recently queried menu.
    bool invoke_native_command(void* owner_hwnd, uint32_t cmd_offset, int screen_x, int screen_y);

    /// @summary Execute an expanded `CustomMenuItem` or registry command template via `ShellExecuteExW`.
    static bool execute_shell_command(
        void* owner_hwnd,
        std::string_view executable,
        std::string_view arguments,
        std::string_view working_dir,
        bool run_as_admin);

    /// @summary Strip Win32 `&` mnemonic accelerators for clean custom Direct2D menu rendering (`&Open` -> `Open`).
    static std::string strip_mnemonics(std::string_view raw_label);

private:
    struct NativeSession;
    std::unique_ptr<NativeSession> active_session_;

    struct CachedVerbSet {
        std::vector<UnifiedMenuItem> file_verbs;
        std::vector<UnifiedMenuItem> folder_verbs;
        std::vector<UnifiedMenuItem> bg_verbs;
        bool ready = false;
    };
    std::shared_ptr<std::pair<std::mutex, CachedVerbSet>> verb_cache_;
};

} // namespace expstrap::shell
