#pragma once
/// @file ThemeSchema.hpp
/// @brief Hand-crafted JSON theme architecture (§2.4 & §11):
///        - Explicit 8–12 color `palette` source of truth
///        - Complete surface tokens: custom window chrome (gradient / 3D bevel / traffic-light / flat),
///          sidebar, tree nodes, list rows (normal/hover/selected/focused), address bar, breadcrumbs,
///          tabs, status bar, scrollbar, context menu (normal/hover/selected/separator/submenu arrow),
///          tooltips, dialogs, progress, buttons, checkbox/radio, inputs, and badges
///        - Typography pairing + typographic scale + density preset (`compact` / `cozy` / `spacious`)
///        - Texture accent (`solid` / `paper` / `scanlines` / `subtle-noise` / `aero-glass`)

#include "Expstrap/Core/Json.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core {

struct RgbaColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;

    float rf() const noexcept { return static_cast<float>(r) / 255.0f; }
    float gf() const noexcept { return static_cast<float>(g) / 255.0f; }
    float bf() const noexcept { return static_cast<float>(b) / 255.0f; }
    float af() const noexcept { return static_cast<float>(a) / 255.0f; }

    static bool parse_hex(std::string_view hex, RgbaColor& out) noexcept;
    std::string to_hex() const;
};

struct ThemeColors {
    RgbaColor background      = {28, 23, 20, 255};
    RgbaColor surface         = {36, 30, 27, 255};
    RgbaColor surface_alt     = {45, 38, 34, 255};
    RgbaColor chrome_bg       = {24, 20, 18, 255};
    RgbaColor chrome_bg_end   = {24, 20, 18, 255}; // != chrome_bg ONLY on faithful OS themes (e.g. Luna Blue / Win7 Aero)
    RgbaColor chrome_text     = {242, 235, 227, 255};
    RgbaColor sidebar         = {24, 20, 18, 255};
    RgbaColor toolbar         = {32, 27, 24, 255};
    RgbaColor tab_active      = {36, 30, 27, 255};
    RgbaColor tab_inactive    = {24, 20, 18, 255};
    RgbaColor input_bg        = {22, 18, 16, 255};
    RgbaColor scrollbar_thumb = {90, 80, 74, 180};
    RgbaColor tooltip_bg      = {38, 32, 28, 250};
    RgbaColor badge_bg        = {54, 45, 40, 255};
    RgbaColor menu_bg         = {34, 29, 26, 252};
    RgbaColor menu_hover      = {217, 119, 6, 48};
    RgbaColor accent          = {217, 119, 6, 255};  // Single accent reserved strictly for focus, selection & primary actions
    RgbaColor accent_hover    = {245, 158, 11, 255};
    RgbaColor selection_bg    = {217, 119, 6, 46};
    RgbaColor hover_bg        = {242, 235, 227, 14};
    RgbaColor text_primary    = {242, 235, 227, 255};
    RgbaColor text_secondary  = {184, 173, 162, 255};
    RgbaColor text_muted      = {128, 118, 108, 255};
    RgbaColor border          = {56, 48, 43, 255};
    RgbaColor bevel_light     = {255, 255, 255, 0};
    RgbaColor bevel_shadow    = {0, 0, 0, 0};
    RgbaColor warning         = {217, 119, 6, 255};
    RgbaColor danger          = {220, 68, 68, 255};
    RgbaColor success         = {56, 161, 105, 255};
};

struct ThemeMetrics {
    float corner_radius   = 4.0f; // Restrained human radius (0–6 px, never bloated 12 px cards)
    float menu_radius     = 4.0f;
    float button_radius   = 3.0f;
    float titlebar_height = 34.0f;
    float tab_height      = 32.0f;
    float row_height      = 27.0f;
    float sidebar_width   = 225.0f;
    float preview_width   = 295.0f;
    float padding         = 8.0f;
    float border_width    = 1.0f; // Hairline 1 px default (`deep-sea` uses 2 px)
    float font_size       = 13.0f;
    float mono_font_size  = 12.0f;
};

struct ThemeEffects {
    bool classic_bevels     = false; // Windows 98 / Windows XP 3D raised/sunken bevels
    bool title_gradient     = false; // Windows XP Luna Blue / Windows 7 Aero title bar gradient
    bool scanlines          = false; // Terminal CRT scanlines (OFF by default per §2.4!)
    bool glass_blur         = false; // Windows 7 Aero only
    bool traffic_lights     = false; // macOS Classic chrome buttons
    std::string texture     = "solid"; // "solid", "paper", "scanlines", "aero-glass"
    float wallpaper_opacity = 0.0f;
    std::string wallpaper_path;
};

struct ThemeDefinition {
    std::string id             = "ember";
    std::string name           = "Ember";
    std::string mood           = "a desk at dusk, lit by a single warm lamp";
    std::string palette_source = "expstrap original warm charcoal & amber";
    std::string author         = "shipri";
    bool is_dark               = true;
    std::string density_preset = "cozy"; // "compact", "cozy", "spacious"
    std::string font_family    = "Inter";
    std::string filename_font  = "";     // Optional distinct font for filenames (e.g. Georgia serif in `paper`)
    std::string mono_font      = "Cascadia Mono";
    std::string icon_set       = "fluent";

    ThemeColors  colors;
    ThemeMetrics metrics;
    ThemeEffects effects;

    static bool from_json(const JsonValue& root, ThemeDefinition& out, std::string* error_out = nullptr);
    static bool from_json_string(std::string_view json_text, ThemeDefinition& out, std::string* error_out = nullptr);
    JsonValue to_json() const;
    std::string to_json_string(int indent = 2) const;

    /// @summary Return all 16 hand-crafted shipped themes (zero generic AI gradients).
    static std::vector<ThemeDefinition> builtin_themes();

    /// @summary Generate a harmonious Adaptive Theme from a single user-picked accent color (`seed_accent`)
    ///          using perceptual OKLCH lightness/chroma derivation (`preset`: `"dark"`, `"light"`, or `"high-contrast"`).
    static ThemeDefinition generate_adaptive_theme(
        const RgbaColor& seed_accent,
        std::string_view preset = "dark",
        std::string_view custom_id = "adaptive-custom",
        std::string_view custom_name = "Adaptive Custom");
};

} // namespace expstrap::core
