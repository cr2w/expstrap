#pragma once
/// @file ThemeSchema.hpp
/// @brief JSON theme definition, color parsing, validation, and built-in theme registry.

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
    RgbaColor background      = {22, 24, 29, 255};
    RgbaColor surface         = {30, 33, 40, 255};
    RgbaColor surface_alt     = {38, 42, 52, 255};
    RgbaColor sidebar         = {25, 27, 33, 255};
    RgbaColor toolbar         = {28, 31, 38, 255};
    RgbaColor tab_active      = {36, 40, 50, 255};
    RgbaColor tab_inactive    = {24, 26, 32, 255};
    RgbaColor menu_bg         = {31, 34, 42, 248};
    RgbaColor menu_hover      = {55, 114, 255, 64};
    RgbaColor accent          = {76, 139, 245, 255};
    RgbaColor accent_hover    = {104, 160, 255, 255};
    RgbaColor selection_bg    = {76, 139, 245, 58};
    RgbaColor hover_bg        = {255, 255, 255, 16};
    RgbaColor text_primary    = {236, 240, 248, 255};
    RgbaColor text_secondary  = {156, 165, 182, 255};
    RgbaColor text_muted      = {112, 120, 136, 255};
    RgbaColor border          = {52, 58, 70, 255};
    RgbaColor bevel_light     = {255, 255, 255, 0};
    RgbaColor bevel_shadow    = {0, 0, 0, 0};
    RgbaColor danger          = {235, 87, 87, 255};
    RgbaColor success         = {68, 204, 136, 255};
};

struct ThemeMetrics {
    float corner_radius   = 6.0f;
    float menu_radius     = 8.0f;
    float button_radius   = 5.0f;
    float row_height      = 28.0f;
    float sidebar_width   = 225.0f;
    float preview_width   = 290.0f;
    float padding         = 8.0f;
    float border_width    = 1.0f;
    float font_size       = 13.0f;
    float mono_font_size  = 12.0f;
};

struct ThemeEffects {
    bool classic_bevels     = false;
    bool scanlines          = false;
    bool glass_blur         = false;
    bool traffic_lights     = false;
    float wallpaper_opacity = 0.0f;
    std::string wallpaper_path;
};

struct ThemeDefinition {
    std::string id          = "default";
    std::string name        = "Default Dark";
    std::string author      = "expstrap";
    bool is_dark            = true;
    std::string font_family = "Segoe UI";
    std::string mono_font   = "Consolas";
    std::string icon_set    = "fluent";

    ThemeColors  colors;
    ThemeMetrics metrics;
    ThemeEffects effects;

    static bool from_json(const JsonValue& root, ThemeDefinition& out, std::string* error_out = nullptr);
    static bool from_json_string(std::string_view json_text, ThemeDefinition& out, std::string* error_out = nullptr);
    JsonValue to_json() const;
    std::string to_json_string(int indent = 2) const;

    /// @summary Return all 13 built-in shipped themes.
    static std::vector<ThemeDefinition> builtin_themes();
};

} // namespace expstrap::core
