#include "Expstrap/Core/ThemeSchema.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace expstrap::core {

namespace {

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool read_opt_color(const JsonValue& colors, std::string_view key, RgbaColor& target, std::string& err) {
    if (!colors.contains(key)) return true;
    const auto& v = colors.get(key);
    if (!v.is_string()) {
        err = "Theme color '" + std::string(key) + "' must be a hex string";
        return false;
    }
    if (!RgbaColor::parse_hex(v.as_string(), target)) {
        err = "Invalid hex color for '" + std::string(key) + "': " + v.as_string();
        return false;
    }
    return true;
}

} // namespace

bool RgbaColor::parse_hex(std::string_view hex, RgbaColor& out) noexcept {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() == 6) {
        const int r1 = hex_nibble(hex[0]), r2 = hex_nibble(hex[1]);
        const int g1 = hex_nibble(hex[2]), g2 = hex_nibble(hex[3]);
        const int b1 = hex_nibble(hex[4]), b2 = hex_nibble(hex[5]);
        if ((r1 | r2 | g1 | g2 | b1 | b2) < 0) return false;
        out = {
            static_cast<uint8_t>((r1 << 4) | r2),
            static_cast<uint8_t>((g1 << 4) | g2),
            static_cast<uint8_t>((b1 << 4) | b2),
            255
        };
        return true;
    }
    if (hex.size() == 8) {
        const int r1 = hex_nibble(hex[0]), r2 = hex_nibble(hex[1]);
        const int g1 = hex_nibble(hex[2]), g2 = hex_nibble(hex[3]);
        const int b1 = hex_nibble(hex[4]), b2 = hex_nibble(hex[5]);
        const int a1 = hex_nibble(hex[6]), a2 = hex_nibble(hex[7]);
        if ((r1 | r2 | g1 | g2 | b1 | b2 | a1 | a2) < 0) return false;
        out = {
            static_cast<uint8_t>((r1 << 4) | r2),
            static_cast<uint8_t>((g1 << 4) | g2),
            static_cast<uint8_t>((b1 << 4) | b2),
            static_cast<uint8_t>((a1 << 4) | a2)
        };
        return true;
    }
    return false;
}

std::string RgbaColor::to_hex() const {
    char buf[12];
    if (a == 255) {
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", r, g, b);
    } else {
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", r, g, b, a);
    }
    return buf;
}

bool ThemeDefinition::from_json(const JsonValue& root, ThemeDefinition& out, std::string* error_out) {
    if (!root.is_object()) {
        if (error_out) *error_out = "Theme root must be a JSON object";
        return false;
    }
    const std::string id   = root.get_string("id");
    const std::string name = root.get_string("name");
    if (id.empty() || name.empty()) {
        if (error_out) *error_out = "Theme JSON requires non-empty 'id' and 'name'";
        return false;
    }

    ThemeDefinition t;
    t.id             = id;
    t.name           = name;
    t.mood           = root.get_string("mood");
    t.palette_source = root.get_string("paletteSource");
    t.author         = root.get_string("author", "shipri");
    t.is_dark        = root.get_bool("isDark", true);
    t.density_preset = root.get_string("densityPreset", "cozy");
    t.font_family    = root.get_string("fontFamily", "Segoe UI");
    t.filename_font  = root.get_string("filenameFont");
    t.mono_font      = root.get_string("monoFont", "Consolas");
    t.icon_set       = root.get_string("iconSet", "fluent");

    std::string err;
    if (root.contains("colors")) {
        const auto& c = root.get("colors");
        if (!c.is_object()) {
            if (error_out) *error_out = "'colors' must be an object";
            return false;
        }
        if (!read_opt_color(c, "background", t.colors.background, err) ||
            !read_opt_color(c, "surface", t.colors.surface, err) ||
            !read_opt_color(c, "surfaceAlt", t.colors.surface_alt, err) ||
            !read_opt_color(c, "chromeBg", t.colors.chrome_bg, err) ||
            !read_opt_color(c, "chromeBgEnd", t.colors.chrome_bg_end, err) ||
            !read_opt_color(c, "chromeText", t.colors.chrome_text, err) ||
            !read_opt_color(c, "sidebar", t.colors.sidebar, err) ||
            !read_opt_color(c, "toolbar", t.colors.toolbar, err) ||
            !read_opt_color(c, "tabActive", t.colors.tab_active, err) ||
            !read_opt_color(c, "tabInactive", t.colors.tab_inactive, err) ||
            !read_opt_color(c, "inputBg", t.colors.input_bg, err) ||
            !read_opt_color(c, "scrollbarThumb", t.colors.scrollbar_thumb, err) ||
            !read_opt_color(c, "tooltipBg", t.colors.tooltip_bg, err) ||
            !read_opt_color(c, "badgeBg", t.colors.badge_bg, err) ||
            !read_opt_color(c, "menuBg", t.colors.menu_bg, err) ||
            !read_opt_color(c, "menuHover", t.colors.menu_hover, err) ||
            !read_opt_color(c, "accent", t.colors.accent, err) ||
            !read_opt_color(c, "accentHover", t.colors.accent_hover, err) ||
            !read_opt_color(c, "selectionBg", t.colors.selection_bg, err) ||
            !read_opt_color(c, "hoverBg", t.colors.hover_bg, err) ||
            !read_opt_color(c, "textPrimary", t.colors.text_primary, err) ||
            !read_opt_color(c, "textSecondary", t.colors.text_secondary, err) ||
            !read_opt_color(c, "textMuted", t.colors.text_muted, err) ||
            !read_opt_color(c, "border", t.colors.border, err) ||
            !read_opt_color(c, "bevelLight", t.colors.bevel_light, err) ||
            !read_opt_color(c, "bevelShadow", t.colors.bevel_shadow, err) ||
            !read_opt_color(c, "warning", t.colors.warning, err) ||
            !read_opt_color(c, "danger", t.colors.danger, err) ||
            !read_opt_color(c, "success", t.colors.success, err)) {
            if (error_out) *error_out = std::move(err);
            return false;
        }
        if (!c.contains("chromeBg"))    t.colors.chrome_bg = t.colors.tab_inactive;
        if (!c.contains("chromeBgEnd")) t.colors.chrome_bg_end = t.colors.chrome_bg;
        if (!c.contains("chromeText"))  t.colors.chrome_text = t.colors.text_primary;
        if (!c.contains("inputBg"))     t.colors.input_bg = t.colors.background;
    }

    if (root.contains("metrics")) {
        const auto& m = root.get("metrics");
        t.metrics.corner_radius   = static_cast<float>(m.get_number("cornerRadius", t.metrics.corner_radius));
        t.metrics.menu_radius     = static_cast<float>(m.get_number("menuRadius", t.metrics.menu_radius));
        t.metrics.button_radius   = static_cast<float>(m.get_number("buttonRadius", t.metrics.button_radius));
        t.metrics.titlebar_height = static_cast<float>(m.get_number("titlebarHeight", t.metrics.titlebar_height));
        t.metrics.tab_height      = static_cast<float>(m.get_number("tabHeight", t.metrics.tab_height));
        t.metrics.row_height      = static_cast<float>(m.get_number("rowHeight", t.metrics.row_height));
        t.metrics.sidebar_width   = static_cast<float>(m.get_number("sidebarWidth", t.metrics.sidebar_width));
        t.metrics.preview_width   = static_cast<float>(m.get_number("previewWidth", t.metrics.preview_width));
        t.metrics.padding         = static_cast<float>(m.get_number("padding", t.metrics.padding));
        t.metrics.border_width    = static_cast<float>(m.get_number("borderWidth", t.metrics.border_width));
        t.metrics.font_size       = static_cast<float>(m.get_number("fontSize", t.metrics.font_size));
        t.metrics.mono_font_size  = static_cast<float>(m.get_number("monoFontSize", t.metrics.mono_font_size));
    }

    if (root.contains("effects")) {
        const auto& e = root.get("effects");
        t.effects.classic_bevels    = e.get_bool("classicBevels", false);
        t.effects.title_gradient    = e.get_bool("titleGradient", false);
        t.effects.scanlines         = e.get_bool("scanlines", false);
        t.effects.glass_blur        = e.get_bool("glassBlur", false);
        t.effects.traffic_lights    = e.get_bool("trafficLights", false);
        t.effects.texture           = e.get_string("texture", "solid");
        t.effects.wallpaper_opacity = static_cast<float>(e.get_number("wallpaperOpacity", 0.0));
        t.effects.wallpaper_path    = e.get_string("wallpaperPath", "");
    }

    out = std::move(t);
    return true;
}

bool ThemeDefinition::from_json_string(std::string_view json_text, ThemeDefinition& out, std::string* error_out) {
    JsonValue root;
    if (!JsonValue::parse(json_text, root, error_out)) {
        return false;
    }
    return from_json(root, out, error_out);
}

JsonValue ThemeDefinition::to_json() const {
    JsonValue root = JsonValue::Object{};
    root["id"]            = id;
    root["name"]          = name;
    root["mood"]          = mood;
    root["paletteSource"] = palette_source;
    root["author"]        = author;
    root["isDark"]        = is_dark;
    root["densityPreset"] = density_preset;
    root["fontFamily"]    = font_family;
    if (!filename_font.empty()) root["filenameFont"] = filename_font;
    root["monoFont"]      = mono_font;
    root["iconSet"]       = icon_set;

    JsonValue c = JsonValue::Object{};
    c["background"]     = colors.background.to_hex();
    c["surface"]        = colors.surface.to_hex();
    c["surfaceAlt"]     = colors.surface_alt.to_hex();
    c["chromeBg"]       = colors.chrome_bg.to_hex();
    c["chromeBgEnd"]    = colors.chrome_bg_end.to_hex();
    c["chromeText"]     = colors.chrome_text.to_hex();
    c["sidebar"]        = colors.sidebar.to_hex();
    c["toolbar"]        = colors.toolbar.to_hex();
    c["tabActive"]      = colors.tab_active.to_hex();
    c["tabInactive"]    = colors.tab_inactive.to_hex();
    c["inputBg"]        = colors.input_bg.to_hex();
    c["scrollbarThumb"] = colors.scrollbar_thumb.to_hex();
    c["tooltipBg"]      = colors.tooltip_bg.to_hex();
    c["badgeBg"]        = colors.badge_bg.to_hex();
    c["menuBg"]         = colors.menu_bg.to_hex();
    c["menuHover"]      = colors.menu_hover.to_hex();
    c["accent"]         = colors.accent.to_hex();
    c["accentHover"]    = colors.accent_hover.to_hex();
    c["selectionBg"]    = colors.selection_bg.to_hex();
    c["hoverBg"]        = colors.hover_bg.to_hex();
    c["textPrimary"]    = colors.text_primary.to_hex();
    c["textSecondary"]  = colors.text_secondary.to_hex();
    c["textMuted"]      = colors.text_muted.to_hex();
    c["border"]         = colors.border.to_hex();
    c["bevelLight"]     = colors.bevel_light.to_hex();
    c["bevelShadow"]    = colors.bevel_shadow.to_hex();
    c["warning"]        = colors.warning.to_hex();
    c["danger"]         = colors.danger.to_hex();
    c["success"]        = colors.success.to_hex();
    root["colors"]      = std::move(c);

    JsonValue m = JsonValue::Object{};
    m["cornerRadius"]   = metrics.corner_radius;
    m["menuRadius"]     = metrics.menu_radius;
    m["buttonRadius"]   = metrics.button_radius;
    m["titlebarHeight"] = metrics.titlebar_height;
    m["tabHeight"]      = metrics.tab_height;
    m["rowHeight"]      = metrics.row_height;
    m["sidebarWidth"]   = metrics.sidebar_width;
    m["previewWidth"]   = metrics.preview_width;
    m["padding"]        = metrics.padding;
    m["borderWidth"]    = metrics.border_width;
    m["fontSize"]       = metrics.font_size;
    m["monoFontSize"]   = metrics.mono_font_size;
    root["metrics"]     = std::move(m);

    JsonValue e = JsonValue::Object{};
    e["classicBevels"]    = effects.classic_bevels;
    e["titleGradient"]    = effects.title_gradient;
    e["scanlines"]        = effects.scanlines;
    e["glassBlur"]        = effects.glass_blur;
    e["trafficLights"]    = effects.traffic_lights;
    e["texture"]          = effects.texture;
    e["wallpaperOpacity"] = effects.wallpaper_opacity;
    e["wallpaperPath"]    = effects.wallpaper_path;
    root["effects"]       = std::move(e);

    return root;
}

std::string ThemeDefinition::to_json_string(int indent) const {
    return to_json().dump(indent);
}

std::vector<ThemeDefinition> ThemeDefinition::builtin_themes() {
    std::vector<ThemeDefinition> list;
    auto c = [](const char* hex) {
        RgbaColor col{};
        RgbaColor::parse_hex(hex, col);
        return col;
    };

    // -----------------------------------------------------------------------
    // ORIGINAL HAND-CRAFTED THEMES (§2.4)
    // -----------------------------------------------------------------------

    // 1. ember — warm charcoal #1C1714, warm off-white #F2EBE3, amber #D97706 reserved for selection/focus only, 4px radius, zero gradients
    {
        ThemeDefinition t;
        t.id             = "ember";
        t.name           = "Ember";
        t.mood           = "ember: a desk at dusk, lit by a single warm lamp";
        t.palette_source = "expstrap original warm charcoal (#1C1714) & raw amber (#D97706)";
        t.font_family    = "Segoe UI";
        t.mono_font      = "Cascadia Mono";
        t.density_preset = "cozy";
        t.colors.background      = c("#1C1714");
        t.colors.surface         = c("#231D19");
        t.colors.surface_alt     = c("#2B241F");
        t.colors.chrome_bg       = c("#171310");
        t.colors.chrome_bg_end   = c("#171310");
        t.colors.chrome_text     = c("#F2EBE3");
        t.colors.sidebar         = c("#191412");
        t.colors.toolbar         = c("#201A17");
        t.colors.tab_active      = c("#231D19");
        t.colors.tab_inactive    = c("#171310");
        t.colors.input_bg        = c("#15110E");
        t.colors.scrollbar_thumb = c("#574A41B8");
        t.colors.menu_bg         = c("#221C18FC");
        t.colors.menu_hover      = c("#D977062E");
        t.colors.accent          = c("#D97706");
        t.colors.accent_hover    = c("#F59E0B");
        t.colors.selection_bg    = c("#D977062C");
        t.colors.hover_bg        = c("#F2EBE30D");
        t.colors.text_primary    = c("#F2EBE3");
        t.colors.text_secondary  = c("#B5A89B");
        t.colors.text_muted      = c("#7D7166");
        t.colors.border          = c("#362E28");
        t.metrics.corner_radius  = 4.0f;
        t.metrics.menu_radius    = 4.0f;
        t.metrics.button_radius  = 3.0f;
        t.metrics.border_width   = 1.0f;
        list.push_back(t);
    }

    // 2. deep-sea — desaturated teal #1A2E33, #D6E8E8 text, accent #5FB3B3 on active tab/focus, 2px crisp structural borders
    {
        ThemeDefinition t;
        t.id             = "deep-sea";
        t.name           = "Deep Sea";
        t.mood           = "deep-sea: instrument panels aboard a quiet research vessel at night";
        t.palette_source = "expstrap original pelagic slate-teal (#1A2E33) & seafoam (#5FB3B3)";
        t.font_family    = "Segoe UI";
        t.mono_font      = "Consolas";
        t.density_preset = "cozy";
        t.colors.background      = c("#1A2E33");
        t.colors.surface         = c("#20373D");
        t.colors.surface_alt     = c("#27424A");
        t.colors.chrome_bg       = c("#152529");
        t.colors.chrome_bg_end   = c("#152529");
        t.colors.chrome_text     = c("#D6E8E8");
        t.colors.sidebar         = c("#17292E");
        t.colors.toolbar         = c("#1D3338");
        t.colors.tab_active      = c("#20373D");
        t.colors.tab_inactive    = c("#152529");
        t.colors.input_bg        = c("#132226");
        t.colors.scrollbar_thumb = c("#4B737BB8");
        t.colors.menu_bg         = c("#1E343AFC");
        t.colors.menu_hover      = c("#5FB3B32E");
        t.colors.accent          = c("#5FB3B3");
        t.colors.accent_hover    = c("#7ACACA");
        t.colors.selection_bg    = c("#5FB3B32A");
        t.colors.hover_bg        = c("#D6E8E80E");
        t.colors.text_primary    = c("#D6E8E8");
        t.colors.text_secondary  = c("#9AB8BA");
        t.colors.text_muted      = c("#69888B");
        t.colors.border          = c("#2F4F57");
        t.metrics.corner_radius  = 2.0f;
        t.metrics.menu_radius    = 2.0f;
        t.metrics.button_radius  = 2.0f;
        t.metrics.border_width   = 2.0f;
        list.push_back(t);
    }

    // 3. paper — warm white #FAF7F0, ink #2B2B2B, iron-oxide rust accent #B7410E, serif filenames (Georgia), 1px hairlines
    {
        ThemeDefinition t;
        t.id             = "paper";
        t.name           = "Paper";
        t.mood           = "paper: archival rag stock, fountain-pen ink, and a rust cloth spine";
        t.palette_source = "expstrap original archival cotton (#FAF7F0), carbon ink (#2B2B2B), rust (#B7410E)";
        t.is_dark        = false;
        t.font_family    = "Segoe UI";
        t.filename_font  = "Georgia";
        t.mono_font      = "Consolas";
        t.density_preset = "spacious";
        t.colors.background      = c("#FAF7F0");
        t.colors.surface         = c("#F3EFE5");
        t.colors.surface_alt     = c("#EAE4D6");
        t.colors.chrome_bg       = c("#EFEAE0");
        t.colors.chrome_bg_end   = c("#EFEAE0");
        t.colors.chrome_text     = c("#2B2B2B");
        t.colors.sidebar         = c("#F4F0E6");
        t.colors.toolbar         = c("#F6F2E9");
        t.colors.tab_active      = c("#FAF7F0");
        t.colors.tab_inactive    = c("#EAE4D6");
        t.colors.input_bg        = c("#FFFFFF");
        t.colors.scrollbar_thumb = c("#B5AC9CB8");
        t.colors.menu_bg         = c("#FAF7F0FC");
        t.colors.menu_hover      = c("#B7410E22");
        t.colors.accent          = c("#B7410E");
        t.colors.accent_hover    = c("#CC4E17");
        t.colors.selection_bg    = c("#B7410E20");
        t.colors.hover_bg        = c("#2B2B2B0B");
        t.colors.text_primary    = c("#2B2B2B");
        t.colors.text_secondary  = c("#59544D");
        t.colors.text_muted      = c("#8A8378");
        t.colors.border          = c("#DCD5C6");
        t.metrics.corner_radius  = 2.0f;
        t.metrics.menu_radius    = 2.0f;
        t.metrics.button_radius  = 2.0f;
        t.metrics.row_height     = 30.0f;
        t.metrics.border_width   = 1.0f;
        t.effects.texture        = "paper";
        list.push_back(t);
    }

    // 4. terminal — pure #000000 background, #00FF7F P31 phosphor green, scanlines OFF by default, monospace, 0px rounding
    {
        ThemeDefinition t;
        t.id             = "terminal";
        t.name           = "Terminal";
        t.mood           = "terminal: a crisp VT220 monochrome phosphor screen in a dark server room";
        t.palette_source = "DEC VT220 P31 green phosphor (#00FF7F) on pure black (#000000)";
        t.font_family    = "Cascadia Mono";
        t.mono_font      = "Cascadia Mono";
        t.icon_set       = "minimal";
        t.density_preset = "compact";
        t.colors.background      = c("#000000");
        t.colors.surface         = c("#050B07");
        t.colors.surface_alt     = c("#0A160F");
        t.colors.chrome_bg       = c("#000000");
        t.colors.chrome_bg_end   = c("#000000");
        t.colors.chrome_text     = c("#00FF7F");
        t.colors.sidebar         = c("#020604");
        t.colors.toolbar         = c("#040906");
        t.colors.tab_active      = c("#0B1A11");
        t.colors.tab_inactive    = c("#000000");
        t.colors.input_bg        = c("#000000");
        t.colors.scrollbar_thumb = c("#00994CB8");
        t.colors.menu_bg         = c("#040A06FC");
        t.colors.menu_hover      = c("#00FF7F30");
        t.colors.accent          = c("#00FF7F");
        t.colors.accent_hover    = c("#52FFA8");
        t.colors.selection_bg    = c("#00FF7F28");
        t.colors.hover_bg        = c("#00FF7F12");
        t.colors.text_primary    = c("#00FF7F");
        t.colors.text_secondary  = c("#00C462");
        t.colors.text_muted      = c("#007A3D");
        t.colors.border          = c("#0E4226");
        t.metrics.corner_radius  = 0.0f;
        t.metrics.menu_radius    = 0.0f;
        t.metrics.button_radius  = 0.0f;
        t.metrics.row_height     = 24.0f;
        t.effects.scanlines      = false; // Explicitly OFF by default per §2.4 (togglable in Settings)
        t.effects.texture        = "scanlines";
        list.push_back(t);
    }

    // -----------------------------------------------------------------------
    // FAITHFUL HISTORICAL OS THEMES (§2.4)
    // -----------------------------------------------------------------------

    // 5. windows-xp — real Luna Blue #0054E3 -> #3A6EA5 gradient title bar, #ECE9D8 parchment dialogs, Tahoma, 3D beveled buttons
    {
        ThemeDefinition t;
        t.id             = "windows-xp";
        t.name           = "Windows XP (Luna Blue)";
        t.mood           = "windows-xp: summer 2002 Bliss hills, Tahoma pixel clarity, and tactile Luna chrome";
        t.palette_source = "Microsoft Windows XP Luna (msstyles DefaultBlue: #0054E3, #3A6EA5, #ECE9D8, #316AC5)";
        t.is_dark        = false;
        t.font_family    = "Tahoma";
        t.icon_set       = "system";
        t.density_preset = "compact";
        t.colors.background      = c("#FFFFFF");
        t.colors.surface         = c("#ECE9D8");
        t.colors.surface_alt     = c("#F5F3E7");
        t.colors.chrome_bg       = c("#0054E3");
        t.colors.chrome_bg_end   = c("#3A6EA5");
        t.colors.chrome_text     = c("#FFFFFF");
        t.colors.sidebar         = c("#D6DFF7");
        t.colors.toolbar         = c("#ECE9D8");
        t.colors.tab_active      = c("#FFFFFF");
        t.colors.tab_inactive    = c("#DEDAC6");
        t.colors.input_bg        = c("#FFFFFF");
        t.colors.scrollbar_thumb = c("#B8CBF5");
        t.colors.menu_bg         = c("#FFFFFF");
        t.colors.menu_hover      = c("#316AC5");
        t.colors.accent          = c("#0054E3");
        t.colors.accent_hover    = c("#2B72EB");
        t.colors.selection_bg    = c("#316AC538");
        t.colors.hover_bg        = c("#316AC518");
        t.colors.text_primary    = c("#000000");
        t.colors.text_secondary  = c("#213863");
        t.colors.text_muted      = c("#6E6D64");
        t.colors.border          = c("#7F9DB9");
        t.colors.bevel_light     = c("#FFFFFF");
        t.colors.bevel_shadow    = c("#ACA899");
        t.colors.danger          = c("#DC3C1E");
        t.metrics.corner_radius  = 3.0f;
        t.metrics.menu_radius    = 0.0f;
        t.metrics.button_radius  = 2.0f;
        t.metrics.row_height     = 23.0f;
        t.metrics.font_size      = 12.0f;
        t.effects.classic_bevels = true;
        t.effects.title_gradient = true;
        list.push_back(t);
    }

    // 6. windows-98 — #C0C0C0 silver face, #000080 -> #1084D0 caption bar, #008080 teal accents, crisp 1px light/shadow bevels
    {
        ThemeDefinition t;
        t.id             = "windows-98";
        t.name           = "Windows 98 Classic";
        t.mood           = "windows-98: chiseled Win32 3D grey steel and navy active captions";
        t.palette_source = "Microsoft Windows 98 Redmond Standard (#C0C0C0, #000080, #1084D0, #008080)";
        t.is_dark        = false;
        t.font_family    = "MS Sans Serif";
        t.icon_set       = "system";
        t.density_preset = "compact";
        t.colors.background      = c("#FFFFFF");
        t.colors.surface         = c("#C0C0C0");
        t.colors.surface_alt     = c("#DFDFDF");
        t.colors.chrome_bg       = c("#000080");
        t.colors.chrome_bg_end   = c("#1084D0");
        t.colors.chrome_text     = c("#FFFFFF");
        t.colors.sidebar         = c("#C0C0C0");
        t.colors.toolbar         = c("#C0C0C0");
        t.colors.tab_active      = c("#DFDFDF");
        t.colors.tab_inactive    = c("#B0B0B0");
        t.colors.input_bg        = c("#FFFFFF");
        t.colors.scrollbar_thumb = c("#C0C0C0");
        t.colors.menu_bg         = c("#C0C0C0");
        t.colors.menu_hover      = c("#000080");
        t.colors.accent          = c("#000080");
        t.colors.accent_hover    = c("#008080");
        t.colors.selection_bg    = c("#00008042");
        t.colors.hover_bg        = c("#00808020");
        t.colors.text_primary    = c("#000000");
        t.colors.text_secondary  = c("#202020");
        t.colors.text_muted      = c("#545454");
        t.colors.border          = c("#808080");
        t.colors.bevel_light     = c("#FFFFFF");
        t.colors.bevel_shadow    = c("#404040");
        t.metrics.corner_radius  = 0.0f;
        t.metrics.menu_radius    = 0.0f;
        t.metrics.button_radius  = 0.0f;
        t.metrics.row_height     = 22.0f;
        t.metrics.font_size      = 12.0f;
        t.effects.classic_bevels = true;
        t.effects.title_gradient = true;
        list.push_back(t);
    }

    // 7. windows-7-aero — translucent sky glass #8CC4FF -> #D4E9FF, Segoe UI 9pt, inner glass highlight
    {
        ThemeDefinition t;
        t.id             = "windows-7-aero";
        t.name           = "Windows 7 Aero";
        t.mood           = "windows-7-aero: frosted sky-blue DWM glass with crisp inner highlights";
        t.palette_source = "Microsoft Windows 7 Aero Glass (#8CC4FF, #D9ECFF, #F1F6FC, #1E88E5)";
        t.is_dark        = false;
        t.font_family    = "Segoe UI";
        t.icon_set       = "system";
        t.density_preset = "cozy";
        t.colors.background      = c("#FFFFFF");
        t.colors.surface         = c("#EDF4FCEB");
        t.colors.surface_alt     = c("#DFEEFC");
        t.colors.chrome_bg       = c("#8CC4FF");
        t.colors.chrome_bg_end   = c("#CBE4FF");
        t.colors.chrome_text     = c("#142233");
        t.colors.sidebar         = c("#F1F6FC");
        t.colors.toolbar         = c("#E3F0FDE6");
        t.colors.tab_active      = c("#FFFFFF");
        t.colors.tab_inactive    = c("#D2E6FA");
        t.colors.input_bg        = c("#FFFFFF");
        t.colors.scrollbar_thumb = c("#9DC4E8");
        t.colors.menu_bg         = c("#F2F7FDF4");
        t.colors.menu_hover      = c("#3399FF38");
        t.colors.accent          = c("#1E88E5");
        t.colors.accent_hover    = c("#42A5F5");
        t.colors.selection_bg    = c("#3399FF34");
        t.colors.hover_bg        = c("#3399FF18");
        t.colors.text_primary    = c("#182230");
        t.colors.text_secondary  = c("#3F536E");
        t.colors.text_muted      = c("#6E829C");
        t.colors.border          = c("#9CC2E6");
        t.metrics.corner_radius  = 4.0f;
        t.metrics.menu_radius    = 3.0f;
        t.metrics.button_radius  = 3.0f;
        t.effects.glass_blur     = true;
        t.effects.title_gradient = true;
        t.effects.texture        = "aero-glass";
        list.push_back(t);
    }

    // 8. macos-classic — traffic-light window controls, 28px compact tab strip, neutral graphite dark
    {
        ThemeDefinition t;
        t.id             = "macos-classic";
        t.name           = "macOS Classic";
        t.mood           = "macos-classic: understated brushed graphite, 28px tab strip, and quiet Finder clarity";
        t.palette_source = "Apple Human Interface Guidelines Dark Graphite (#1E1E1E, #28282A, #0A84FF)";
        t.font_family    = "Segoe UI";
        t.density_preset = "compact";
        t.colors.background      = c("#1E1E1E");
        t.colors.surface         = c("#262628");
        t.colors.surface_alt     = c("#303033");
        t.colors.chrome_bg       = c("#2A2A2C");
        t.colors.chrome_bg_end   = c("#2A2A2C");
        t.colors.chrome_text     = c("#EBEBF0");
        t.colors.sidebar         = c("#222224");
        t.colors.toolbar         = c("#2A2A2C");
        t.colors.tab_active      = c("#363639");
        t.colors.tab_inactive    = c("#232325");
        t.colors.input_bg        = c("#1B1B1D");
        t.colors.scrollbar_thumb = c("#636366B8");
        t.colors.menu_bg         = c("#28282AF6");
        t.colors.menu_hover      = c("#0A84FF48");
        t.colors.accent          = c("#0A84FF");
        t.colors.accent_hover    = c("#409CFF");
        t.colors.selection_bg    = c("#0A84FF3C");
        t.colors.hover_bg        = c("#FFFFFF10");
        t.colors.text_primary    = c("#F2F2F7");
        t.colors.text_secondary  = c("#AEAEB2");
        t.colors.text_muted      = c("#7C7C80");
        t.colors.border          = c("#38383A");
        t.metrics.corner_radius  = 6.0f;
        t.metrics.menu_radius    = 6.0f;
        t.metrics.button_radius  = 5.0f;
        t.metrics.tab_height     = 28.0f;
        t.effects.traffic_lights = true;
        list.push_back(t);
    }

    // -----------------------------------------------------------------------
    // COMMUNITY-PALETTE-INSPIRED THEMES (§2.4)
    // -----------------------------------------------------------------------

    // 9. nord — Sven Greb's Nord Polar Night & Frost (#2E3440, #3B4252, #88C0D0)
    {
        ThemeDefinition t;
        t.id             = "nord";
        t.name           = "Nord";
        t.mood           = "nord: arctic polar night slate with a single glacier-frost accent";
        t.palette_source = "Nord Theme by Arctic Ice Studio (https://www.nordtheme.com — nord0..nord15)";
        t.colors.background      = c("#2E3440");
        t.colors.surface         = c("#3B4252");
        t.colors.surface_alt     = c("#434C5E");
        t.colors.chrome_bg       = c("#272C36");
        t.colors.chrome_bg_end   = c("#272C36");
        t.colors.chrome_text     = c("#ECEFF4");
        t.colors.sidebar         = c("#292E39");
        t.colors.toolbar         = c("#333A47");
        t.colors.tab_active      = c("#3B4252");
        t.colors.tab_inactive    = c("#272C36");
        t.colors.input_bg        = c("#262B35");
        t.colors.menu_bg         = c("#3B4252FA");
        t.colors.menu_hover      = c("#88C0D036");
        t.colors.accent          = c("#88C0D0");
        t.colors.accent_hover    = c("#8FBCBB");
        t.colors.selection_bg    = c("#88C0D030");
        t.colors.text_primary    = c("#ECEFF4");
        t.colors.text_secondary  = c("#D8DEE9");
        t.colors.text_muted      = c("#81A1C1");
        t.colors.border          = c("#4C566A");
        t.colors.danger          = c("#BF616A");
        t.colors.success         = c("#A3BE8C");
        t.metrics.corner_radius  = 4.0f;
        list.push_back(t);
    }

    // 10. gruvbox-dark — Pavel Pertsev's Gruvbox Dark Medium (#282828, #EBDBB2, #FE8019)
    {
        ThemeDefinition t;
        t.id             = "gruvbox-dark";
        t.name           = "Gruvbox Dark";
        t.mood           = "gruvbox-dark: warm retro-groove earth tones for long midnight sessions";
        t.palette_source = "Gruvbox by morhetz (https://github.com/morhetz/gruvbox — dark0 #282828, fg1 #EBDBB2, orange #FE8019)";
        t.colors.background      = c("#282828");
        t.colors.surface         = c("#32302F");
        t.colors.surface_alt     = c("#3C3836");
        t.colors.chrome_bg       = c("#1D2021");
        t.colors.chrome_bg_end   = c("#1D2021");
        t.colors.chrome_text     = c("#EBDBB2");
        t.colors.sidebar         = c("#1D2021");
        t.colors.toolbar         = c("#282828");
        t.colors.tab_active      = c("#32302F");
        t.colors.tab_inactive    = c("#1D2021");
        t.colors.input_bg        = c("#1D2021");
        t.colors.menu_bg         = c("#32302FFA");
        t.colors.menu_hover      = c("#FE801933");
        t.colors.accent          = c("#FE8019");
        t.colors.accent_hover    = c("#FABD2F");
        t.colors.selection_bg    = c("#FE80192E");
        t.colors.text_primary    = c("#EBDBB2");
        t.colors.text_secondary  = c("#D5C4A1");
        t.colors.text_muted      = c("#928374");
        t.colors.border          = c("#504945");
        t.colors.danger          = c("#FB4934");
        t.colors.success         = c("#B8BB26");
        t.metrics.corner_radius  = 3.0f;
        list.push_back(t);
    }

    // 11. catppuccin-mocha — Catppuccin Mocha (#1E1E2E, #CDD6F4, single Sapphire #74C7EC accent)
    {
        ThemeDefinition t;
        t.id             = "catppuccin-mocha";
        t.name           = "Catppuccin Mocha";
        t.mood           = "catppuccin-mocha: soothing espresso surfaces with calm sapphire focus";
        t.palette_source = "Catppuccin Mocha (https://github.com/catppuccin/catppuccin — Base #1E1E2E, Mantle #181825, Sapphire #74C7EC)";
        t.colors.background      = c("#1E1E2E");
        t.colors.surface         = c("#24273A");
        t.colors.surface_alt     = c("#313244");
        t.colors.chrome_bg       = c("#11111B");
        t.colors.chrome_bg_end   = c("#11111B");
        t.colors.chrome_text     = c("#CDD6F4");
        t.colors.sidebar         = c("#181825");
        t.colors.toolbar         = c("#1E1E2E");
        t.colors.tab_active      = c("#24273A");
        t.colors.tab_inactive    = c("#11111B");
        t.colors.input_bg        = c("#181825");
        t.colors.menu_bg         = c("#24273AFA");
        t.colors.menu_hover      = c("#74C7EC30");
        t.colors.accent          = c("#74C7EC");
        t.colors.accent_hover    = c("#89DCEB");
        t.colors.selection_bg    = c("#74C7EC2B");
        t.colors.text_primary    = c("#CDD6F4");
        t.colors.text_secondary  = c("#BAC2DE");
        t.colors.text_muted      = c("#7F849C");
        t.colors.border          = c("#313244");
        t.colors.danger          = c("#F38BA8");
        t.colors.success         = c("#A6E3A1");
        t.metrics.corner_radius  = 4.0f;
        list.push_back(t);
    }

    // 12. solarized-dark — Ethan Schoonover's Solarized Dark (#002B36, #073642, #839496, #268BD2)
    {
        ThemeDefinition t;
        t.id             = "solarized-dark";
        t.name           = "Solarized Dark";
        t.mood           = "solarized-dark: precision CIELAB lightness relationships for zero eye fatigue";
        t.palette_source = "Solarized by Ethan Schoonover (https://ethanschoonover.com/solarized/ — base03 #002B36, blue #268BD2)";
        t.colors.background      = c("#002B36");
        t.colors.surface         = c("#073642");
        t.colors.surface_alt     = c("#0B4352");
        t.colors.chrome_bg       = c("#00212B");
        t.colors.chrome_bg_end   = c("#00212B");
        t.colors.chrome_text     = c("#93A1A1");
        t.colors.sidebar         = c("#00252F");
        t.colors.toolbar         = c("#073642");
        t.colors.tab_active      = c("#073642");
        t.colors.tab_inactive    = c("#00212B");
        t.colors.input_bg        = c("#00212B");
        t.colors.menu_bg         = c("#073642FA");
        t.colors.menu_hover      = c("#268BD236");
        t.colors.accent          = c("#268BD2");
        t.colors.accent_hover    = c("#2AA198");
        t.colors.selection_bg    = c("#268BD230");
        t.colors.text_primary    = c("#93A1A1");
        t.colors.text_secondary  = c("#839496");
        t.colors.text_muted      = c("#586E75");
        t.colors.border          = c("#0E4959");
        t.colors.danger          = c("#DC322F");
        t.colors.success         = c("#859900");
        t.metrics.corner_radius  = 2.0f;
        list.push_back(t);
    }

    // 13. tokyonight — Enkia's Tokyo Night Storm/Night (#1A1B26, #C0CAF5, single #7AA2F7 accent)
    {
        ThemeDefinition t;
        t.id             = "tokyonight";
        t.name           = "Tokyo Night";
        t.mood           = "tokyonight: rain-washed Shibuya asphalt after midnight under quiet indigo lamps";
        t.palette_source = "Tokyo Night by enkia (https://github.com/enkia/tokyo-night-vscode-theme — #1A1B26, #16161E, #7AA2F7)";
        t.colors.background      = c("#1A1B26");
        t.colors.surface         = c("#24283B");
        t.colors.surface_alt     = c("#292E42");
        t.colors.chrome_bg       = c("#16161E");
        t.colors.chrome_bg_end   = c("#16161E");
        t.colors.chrome_text     = c("#C0CAF5");
        t.colors.sidebar         = c("#16161E");
        t.colors.toolbar         = c("#1F2335");
        t.colors.tab_active      = c("#24283B");
        t.colors.tab_inactive    = c("#16161E");
        t.colors.input_bg        = c("#16161E");
        t.colors.menu_bg         = c("#1F2335FA");
        t.colors.menu_hover      = c("#7AA2F730");
        t.colors.accent          = c("#7AA2F7");
        t.colors.accent_hover    = c("#89DDFF");
        t.colors.selection_bg    = c("#7AA2F72B");
        t.colors.text_primary    = c("#C0CAF5");
        t.colors.text_secondary  = c("#A9B1D6");
        t.colors.text_muted      = c("#565F89");
        t.colors.border          = c("#292E42");
        t.colors.danger          = c("#F7768E");
        t.colors.success         = c("#9ECE6A");
        t.metrics.corner_radius  = 4.0f;
        list.push_back(t);
    }

    // 14. amoled — Zero-emission OLED black (#000000) with crisp steel-blue focus, minimal flat chrome
    {
        ThemeDefinition t;
        t.id             = "amoled";
        t.name           = "AMOLED Pitch";
        t.mood           = "amoled: zero-nit OLED subpixels off, minimal hairline geometry";
        t.palette_source = "True 0-nit OLED pitch black (#000000) with neutral zinc borders (#1E2026) and #3B82F6 focus";
        t.colors.background      = c("#000000");
        t.colors.surface         = c("#090A0D");
        t.colors.surface_alt     = c("#12141A");
        t.colors.chrome_bg       = c("#000000");
        t.colors.chrome_bg_end   = c("#000000");
        t.colors.chrome_text     = c("#F4F4F6");
        t.colors.sidebar         = c("#000000");
        t.colors.toolbar         = c("#060709");
        t.colors.tab_active      = c("#0E1015");
        t.colors.tab_inactive    = c("#000000");
        t.colors.input_bg        = c("#000000");
        t.colors.menu_bg         = c("#0A0B0FFA");
        t.colors.menu_hover      = c("#3B82F632");
        t.colors.accent          = c("#3B82F6");
        t.colors.accent_hover    = c("#60A5FA");
        t.colors.selection_bg    = c("#3B82F62C");
        t.colors.text_primary    = c("#F4F4F6");
        t.colors.text_secondary  = c("#A1A1AA");
        t.colors.text_muted      = c("#63636E");
        t.colors.border          = c("#1E2026");
        t.metrics.corner_radius  = 2.0f;
        t.metrics.menu_radius    = 2.0f;
        t.metrics.button_radius  = 2.0f;
        list.push_back(t);
    }

    // 15. dusk — Muted plum background, warm parchment text, single coral focus ring, serif labels (§6)
    {
        ThemeDefinition t;
        t.id             = "dusk";
        t.name           = "Dusk";
        t.mood           = "dusk: muted plum evening shadow, warm parchment ink, and a single coral focus mark";
        t.palette_source = "Hand-crafted muted plum (#231C26 / #2C2330) with warm parchment (#F2EAE1) and coral (#E06C58)";
        t.is_dark        = true;
        t.font_family    = "Georgia";
        t.filename_font  = "Georgia";
        t.mono_font      = "Cascadia Mono";
        t.colors.background      = c("#231C26");
        t.colors.surface         = c("#2C2330");
        t.colors.surface_alt     = c("#362B3B");
        t.colors.chrome_bg       = c("#1C161F");
        t.colors.chrome_bg_end   = c("#1C161F");
        t.colors.chrome_text     = c("#F2EAE1");
        t.colors.sidebar         = c("#1E1821");
        t.colors.toolbar         = c("#271F2B");
        t.colors.tab_active      = c("#2C2330");
        t.colors.tab_inactive    = c("#1C161F");
        t.colors.input_bg        = c("#1B151E");
        t.colors.menu_bg         = c("#29212DFA");
        t.colors.menu_hover      = c("#E06C5830");
        t.colors.accent          = c("#E06C58");
        t.colors.accent_hover    = c("#EB8472");
        t.colors.selection_bg    = c("#E06C582B");
        t.colors.hover_bg        = c("#F2EAE112");
        t.colors.text_primary    = c("#F2EAE1");
        t.colors.text_secondary  = c("#C2B5AC");
        t.colors.text_muted      = c("#8A7B7C");
        t.colors.border          = c("#423548");
        t.colors.warning         = c("#D99B4E");
        t.colors.danger          = c("#D95353");
        t.colors.success         = c("#6BAE82");
        t.metrics.corner_radius  = 4.0f;
        t.metrics.menu_radius    = 4.0f;
        t.metrics.button_radius  = 3.0f;
        list.push_back(t);
    }

    // 16. workbench — Off-white drafting table paper, black ink, thin blueprint hairline, monospace filenames (§6)
    {
        ThemeDefinition t;
        t.id             = "workbench";
        t.name           = "Workbench";
        t.mood           = "workbench: off-white drafting vellum, India ink, thin blueprint rules, and monospace filenames";
        t.palette_source = "Drafting-table vellum (#F6F5F0), black ink (#141517), blueprint rule (#1D5AA6)";
        t.is_dark        = false;
        t.font_family    = "Segoe UI";
        t.filename_font  = "Consolas";
        t.mono_font      = "Consolas";
        t.colors.background      = c("#F6F5F0");
        t.colors.surface         = c("#ECEAE2");
        t.colors.surface_alt     = c("#E1DFD5");
        t.colors.chrome_bg       = c("#E5E3DA");
        t.colors.chrome_bg_end   = c("#E5E3DA");
        t.colors.chrome_text     = c("#141517");
        t.colors.sidebar         = c("#EAE8DF");
        t.colors.toolbar         = c("#EFECE4");
        t.colors.tab_active      = c("#F6F5F0");
        t.colors.tab_inactive    = c("#E5E3DA");
        t.colors.input_bg        = c("#FFFFFF");
        t.colors.menu_bg         = c("#F9F8F4FC");
        t.colors.menu_hover      = c("#1D5AA622");
        t.colors.accent          = c("#1D5AA6");
        t.colors.accent_hover    = c("#286EC4");
        t.colors.selection_bg    = c("#1D5AA620");
        t.colors.hover_bg        = c("#1415170D");
        t.colors.text_primary    = c("#141517");
        t.colors.text_secondary  = c("#4A4D52");
        t.colors.text_muted      = c("#767A82");
        t.colors.border          = c("#C8C5BA");
        t.colors.warning         = c("#B45309");
        t.colors.danger          = c("#B91C1C");
        t.colors.success         = c("#15803D");
        t.metrics.corner_radius  = 2.0f;
        t.metrics.menu_radius    = 2.0f;
        t.metrics.button_radius  = 2.0f;
        t.metrics.border_width   = 1.0f;
        list.push_back(t);
    }

    return list;
}

namespace {

// Björn Ottosson's perceptual Oklab / OKLCH <-> sRGB conversion (§3.3 mandate: never HSB-naive!)
struct Oklch {
    double L = 0.5; // [0..1] perceptual lightness
    double C = 0.1; // [0..0.4] chroma
    double h = 0.0; // hue angle in radians
};

double srgb_to_linear(uint8_t u) noexcept {
    const double c = static_cast<double>(u) / 255.0;
    return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
}

uint8_t linear_to_srgb(double c) noexcept {
    c = std::clamp(c, 0.0, 1.0);
    const double s = (c <= 0.0031308) ? (12.92 * c) : (1.055 * std::pow(c, 1.0 / 2.4) - 0.055);
    return static_cast<uint8_t>(std::clamp(std::lround(s * 255.0), 0L, 255L));
}

Oklch rgba_to_oklch(const RgbaColor& col) noexcept {
    const double r = srgb_to_linear(col.r);
    const double g = srgb_to_linear(col.g);
    const double b = srgb_to_linear(col.b);

    const double l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b;
    const double m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b;
    const double s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b;

    const double l_ = std::cbrt(std::max(0.0, l));
    const double m_ = std::cbrt(std::max(0.0, m));
    const double s_ = std::cbrt(std::max(0.0, s));

    const double ok_L = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_;
    const double ok_a = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_;
    const double ok_b = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_;

    const double C = std::sqrt(ok_a * ok_a + ok_b * ok_b);
    const double h = (C < 1e-6) ? 0.0 : std::atan2(ok_b, ok_a);
    return {ok_L, C, h};
}

RgbaColor oklch_to_rgba(double L, double C, double h, uint8_t alpha = 255) noexcept {
    L = std::clamp(L, 0.0, 1.0);
    C = std::max(0.0, C);
    // Gamut-softening for extreme lightness/chroma combinations so channels never clip harshly
    auto to_lin = [&](double c_try) {
        const double ok_a = c_try * std::cos(h);
        const double ok_b = c_try * std::sin(h);
        const double l_ = L + 0.3963377774 * ok_a + 0.2158037573 * ok_b;
        const double m_ = L - 0.1055613458 * ok_a - 0.0638541728 * ok_b;
        const double s_ = L - 0.0894841775 * ok_a - 1.2914855480 * ok_b;
        const double l = l_ * l_ * l_;
        const double m = m_ * m_ * m_;
        const double s = s_ * s_ * s_;
        struct Lin { double r, g, b; };
        return Lin{
            +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
            -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
            -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
        };
    };

    double lo = 0.0, hi = C;
    auto res = to_lin(C);
    if (res.r < 0.0 || res.r > 1.0 || res.g < 0.0 || res.g > 1.0 || res.b < 0.0 || res.b > 1.0) {
        for (int iter = 0; iter < 12; ++iter) {
            const double mid = 0.5 * (lo + hi);
            const auto mlin = to_lin(mid);
            if (mlin.r >= -0.001 && mlin.r <= 1.001 &&
                mlin.g >= -0.001 && mlin.g <= 1.001 &&
                mlin.b >= -0.001 && mlin.b <= 1.001) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        res = to_lin(lo);
    }
    return {linear_to_srgb(res.r), linear_to_srgb(res.g), linear_to_srgb(res.b), alpha};
}

} // namespace

ThemeDefinition ThemeDefinition::generate_adaptive_theme(
    const RgbaColor& seed_accent,
    std::string_view preset,
    std::string_view custom_id,
    std::string_view custom_name) {
    const Oklch seed = rgba_to_oklch(seed_accent);
    const double h = seed.h;
    const double acc_L = (preset == "light")
        ? std::clamp(seed.L, 0.42, 0.58)
        : (preset == "high-contrast" ? std::clamp(seed.L, 0.72, 0.86) : std::clamp(seed.L, 0.62, 0.78));
    const double acc_C = std::clamp(seed.C, 0.09, 0.22);

    ThemeDefinition t;
    t.id             = custom_id.empty() ? "adaptive-custom" : std::string(custom_id);
    t.name           = custom_name.empty() ? "Adaptive Custom" : std::string(custom_name);
    t.mood           = "adaptive: OKLCH harmonious surface scale derived from " + seed_accent.to_hex() + " (" + std::string(preset) + ")";
    t.palette_source = "OKLCH perceptual derivation from seed " + seed_accent.to_hex();
    t.is_dark        = (preset != "light");

    const RgbaColor accent = oklch_to_rgba(acc_L, acc_C, h, 255);
    const RgbaColor accent_hov = oklch_to_rgba(std::clamp(acc_L + (t.is_dark ? 0.07 : -0.06), 0.15, 0.92), acc_C, h, 255);

    if (preset == "high-contrast") {
        t.colors.background      = {0, 0, 0, 255};
        t.colors.surface         = oklch_to_rgba(0.14, 0.012, h, 255);
        t.colors.surface_alt     = oklch_to_rgba(0.20, 0.018, h, 255);
        t.colors.chrome_bg       = {0, 0, 0, 255};
        t.colors.chrome_bg_end   = {0, 0, 0, 255};
        t.colors.chrome_text     = {255, 255, 255, 255};
        t.colors.sidebar         = {4, 4, 6, 255};
        t.colors.toolbar         = oklch_to_rgba(0.12, 0.010, h, 255);
        t.colors.tab_active      = t.colors.surface;
        t.colors.tab_inactive    = {0, 0, 0, 255};
        t.colors.input_bg        = {0, 0, 0, 255};
        t.colors.menu_bg         = oklch_to_rgba(0.15, 0.014, h, 252);
        t.colors.text_primary    = {255, 255, 255, 255};
        t.colors.text_secondary  = oklch_to_rgba(0.88, 0.012, h, 255);
        t.colors.text_muted      = oklch_to_rgba(0.72, 0.014, h, 255);
        t.colors.border          = oklch_to_rgba(0.55, 0.045, h, 255);
        t.metrics.border_width   = 1.5f;
        t.metrics.corner_radius  = 2.0f;
    } else if (preset == "light") {
        t.colors.background      = oklch_to_rgba(0.975, 0.008, h, 255);
        t.colors.surface         = oklch_to_rgba(0.945, 0.012, h, 255);
        t.colors.surface_alt     = oklch_to_rgba(0.910, 0.016, h, 255);
        t.colors.chrome_bg       = oklch_to_rgba(0.925, 0.014, h, 255);
        t.colors.chrome_bg_end   = t.colors.chrome_bg;
        t.colors.chrome_text     = oklch_to_rgba(0.20, 0.018, h, 255);
        t.colors.sidebar         = oklch_to_rgba(0.935, 0.013, h, 255);
        t.colors.toolbar         = oklch_to_rgba(0.955, 0.010, h, 255);
        t.colors.tab_active      = t.colors.background;
        t.colors.tab_inactive    = t.colors.chrome_bg;
        t.colors.input_bg        = {255, 255, 255, 255};
        t.colors.menu_bg         = oklch_to_rgba(0.985, 0.006, h, 252);
        t.colors.text_primary    = oklch_to_rgba(0.19, 0.018, h, 255);
        t.colors.text_secondary  = oklch_to_rgba(0.38, 0.020, h, 255);
        t.colors.text_muted      = oklch_to_rgba(0.54, 0.018, h, 255);
        t.colors.border          = oklch_to_rgba(0.82, 0.022, h, 255);
        t.colors.hover_bg        = {20, 20, 24, 14};
        t.metrics.corner_radius  = 4.0f;
    } else {
        // Default Adaptive Dark — warm/cool-tinted neutral surfaces harmonized in OKLCH
        const double surf_c = std::min(0.024, seed.C * 0.16);
        t.colors.background      = oklch_to_rgba(0.205, surf_c, h, 255);
        t.colors.surface         = oklch_to_rgba(0.245, surf_c * 1.1, h, 255);
        t.colors.surface_alt     = oklch_to_rgba(0.285, surf_c * 1.2, h, 255);
        t.colors.chrome_bg       = oklch_to_rgba(0.175, surf_c * 0.9, h, 255);
        t.colors.chrome_bg_end   = t.colors.chrome_bg;
        t.colors.chrome_text     = oklch_to_rgba(0.935, 0.010, h, 255);
        t.colors.sidebar         = oklch_to_rgba(0.185, surf_c, h, 255);
        t.colors.toolbar         = oklch_to_rgba(0.225, surf_c, h, 255);
        t.colors.tab_active      = t.colors.surface;
        t.colors.tab_inactive    = t.colors.chrome_bg;
        t.colors.input_bg        = oklch_to_rgba(0.165, surf_c * 0.8, h, 255);
        t.colors.menu_bg         = oklch_to_rgba(0.235, surf_c, h, 252);
        t.colors.text_primary    = oklch_to_rgba(0.940, 0.010, h, 255);
        t.colors.text_secondary  = oklch_to_rgba(0.760, 0.014, h, 255);
        t.colors.text_muted      = oklch_to_rgba(0.570, 0.016, h, 255);
        t.colors.border          = oklch_to_rgba(0.340, surf_c * 1.35, h, 255);
        t.colors.hover_bg        = {255, 255, 255, 14};
        t.metrics.corner_radius  = 4.0f;
    }

    t.colors.accent       = accent;
    t.colors.accent_hover = accent_hov;
    t.colors.selection_bg = {accent.r, accent.g, accent.b, static_cast<uint8_t>(preset == "high-contrast" ? 76 : 46)};
    t.colors.menu_hover   = {accent.r, accent.g, accent.b, static_cast<uint8_t>(preset == "high-contrast" ? 80 : 48)};
    t.colors.scrollbar_thumb = oklch_to_rgba(t.is_dark ? 0.45 : 0.65, 0.015, h, 180);
    return t;
}

} // namespace expstrap::core
