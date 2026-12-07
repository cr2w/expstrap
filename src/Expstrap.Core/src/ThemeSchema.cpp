#include "Expstrap/Core/ThemeSchema.hpp"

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
    const std::string id = root.get_string("id");
    const std::string name = root.get_string("name");
    if (id.empty() || name.empty()) {
        if (error_out) *error_out = "Theme JSON requires non-empty 'id' and 'name'";
        return false;
    }

    ThemeDefinition t;
    t.id          = id;
    t.name        = name;
    t.author      = root.get_string("author", "user");
    t.is_dark     = root.get_bool("isDark", true);
    t.font_family = root.get_string("fontFamily", "Segoe UI");
    t.mono_font   = root.get_string("monoFont", "Consolas");
    t.icon_set    = root.get_string("iconSet", "fluent");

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
            !read_opt_color(c, "sidebar", t.colors.sidebar, err) ||
            !read_opt_color(c, "toolbar", t.colors.toolbar, err) ||
            !read_opt_color(c, "tabActive", t.colors.tab_active, err) ||
            !read_opt_color(c, "tabInactive", t.colors.tab_inactive, err) ||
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
            !read_opt_color(c, "danger", t.colors.danger, err) ||
            !read_opt_color(c, "success", t.colors.success, err)) {
            if (error_out) *error_out = std::move(err);
            return false;
        }
    }

    if (root.contains("metrics")) {
        const auto& m = root.get("metrics");
        t.metrics.corner_radius  = static_cast<float>(m.get_number("cornerRadius", t.metrics.corner_radius));
        t.metrics.menu_radius    = static_cast<float>(m.get_number("menuRadius", t.metrics.menu_radius));
        t.metrics.button_radius  = static_cast<float>(m.get_number("buttonRadius", t.metrics.button_radius));
        t.metrics.row_height     = static_cast<float>(m.get_number("rowHeight", t.metrics.row_height));
        t.metrics.sidebar_width  = static_cast<float>(m.get_number("sidebarWidth", t.metrics.sidebar_width));
        t.metrics.preview_width  = static_cast<float>(m.get_number("previewWidth", t.metrics.preview_width));
        t.metrics.padding        = static_cast<float>(m.get_number("padding", t.metrics.padding));
        t.metrics.border_width   = static_cast<float>(m.get_number("borderWidth", t.metrics.border_width));
        t.metrics.font_size      = static_cast<float>(m.get_number("fontSize", t.metrics.font_size));
        t.metrics.mono_font_size = static_cast<float>(m.get_number("monoFontSize", t.metrics.mono_font_size));
    }

    if (root.contains("effects")) {
        const auto& e = root.get("effects");
        t.effects.classic_bevels    = e.get_bool("classicBevels", false);
        t.effects.scanlines         = e.get_bool("scanlines", false);
        t.effects.glass_blur        = e.get_bool("glassBlur", false);
        t.effects.traffic_lights    = e.get_bool("trafficLights", false);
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
    root["id"]         = id;
    root["name"]       = name;
    root["author"]     = author;
    root["isDark"]     = is_dark;
    root["fontFamily"] = font_family;
    root["monoFont"]   = mono_font;
    root["iconSet"]    = icon_set;

    JsonValue c = JsonValue::Object{};
    c["background"]    = colors.background.to_hex();
    c["surface"]       = colors.surface.to_hex();
    c["surfaceAlt"]    = colors.surface_alt.to_hex();
    c["sidebar"]       = colors.sidebar.to_hex();
    c["toolbar"]       = colors.toolbar.to_hex();
    c["tabActive"]     = colors.tab_active.to_hex();
    c["tabInactive"]   = colors.tab_inactive.to_hex();
    c["menuBg"]        = colors.menu_bg.to_hex();
    c["menuHover"]     = colors.menu_hover.to_hex();
    c["accent"]        = colors.accent.to_hex();
    c["accentHover"]   = colors.accent_hover.to_hex();
    c["selectionBg"]   = colors.selection_bg.to_hex();
    c["hoverBg"]       = colors.hover_bg.to_hex();
    c["textPrimary"]   = colors.text_primary.to_hex();
    c["textSecondary"] = colors.text_secondary.to_hex();
    c["textMuted"]     = colors.text_muted.to_hex();
    c["border"]        = colors.border.to_hex();
    c["bevelLight"]    = colors.bevel_light.to_hex();
    c["bevelShadow"]   = colors.bevel_shadow.to_hex();
    c["danger"]        = colors.danger.to_hex();
    c["success"]       = colors.success.to_hex();
    root["colors"]     = std::move(c);

    JsonValue m = JsonValue::Object{};
    m["cornerRadius"]  = metrics.corner_radius;
    m["menuRadius"]    = metrics.menu_radius;
    m["buttonRadius"]  = metrics.button_radius;
    m["rowHeight"]     = metrics.row_height;
    m["sidebarWidth"]  = metrics.sidebar_width;
    m["previewWidth"]  = metrics.preview_width;
    m["padding"]       = metrics.padding;
    m["borderWidth"]   = metrics.border_width;
    m["fontSize"]      = metrics.font_size;
    m["monoFontSize"]  = metrics.mono_font_size;
    root["metrics"]    = std::move(m);

    JsonValue e = JsonValue::Object{};
    e["classicBevels"]    = effects.classic_bevels;
    e["scanlines"]        = effects.scanlines;
    e["glassBlur"]        = effects.glass_blur;
    e["trafficLights"]    = effects.traffic_lights;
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

    // 1. default (clean dark)
    {
        ThemeDefinition t;
        t.id = "default";
        t.name = "Default Dark";
        list.push_back(t);
    }

    // 2. amoled (pure black)
    {
        ThemeDefinition t;
        t.id = "amoled";
        t.name = "AMOLED Black";
        t.colors.background   = c("#000000");
        t.colors.surface      = c("#08080A");
        t.colors.surface_alt  = c("#121318");
        t.colors.sidebar      = c("#030304");
        t.colors.toolbar      = c("#060608");
        t.colors.tab_active   = c("#121318");
        t.colors.tab_inactive = c("#000000");
        t.colors.menu_bg      = c("#0A0A0DF8");
        t.colors.accent       = c("#3B82F6");
        t.colors.accent_hover = c("#60A5FA");
        t.colors.selection_bg = c("#3B82F640");
        t.colors.border       = c("#1F222A");
        t.colors.text_primary = c("#FFFFFF");
        list.push_back(t);
    }

    // 3. windows-xp (Luna Blue, classic bevels, Tahoma)
    {
        ThemeDefinition t;
        t.id = "windows-xp";
        t.name = "Windows XP (Luna Blue)";
        t.is_dark = false;
        t.font_family = "Tahoma";
        t.icon_set = "classic-xp";
        t.colors.background     = c("#FFFFFF");
        t.colors.surface        = c("#ECE9D8");
        t.colors.surface_alt    = c("#F5F4EA");
        t.colors.sidebar        = c("#D6DFF7");
        t.colors.toolbar        = c("#ECE9D8");
        t.colors.tab_active     = c("#FFFFFF");
        t.colors.tab_inactive   = c("#D8D4C0");
        t.colors.menu_bg        = c("#FFFFFF");
        t.colors.menu_hover     = c("#316AC5");
        t.colors.accent         = c("#0054E3");
        t.colors.accent_hover   = c("#2874F0");
        t.colors.selection_bg   = c("#316AC545");
        t.colors.hover_bg       = c("#316AC520");
        t.colors.text_primary   = c("#000000");
        t.colors.text_secondary = c("#2B3E63");
        t.colors.text_muted     = c("#6B6A63");
        t.colors.border         = c("#7F9DB9");
        t.colors.bevel_light    = c("#FFFFFF");
        t.colors.bevel_shadow   = c("#ACA899");
        t.metrics.corner_radius = 3.0f;
        t.metrics.menu_radius   = 0.0f;
        t.metrics.button_radius = 3.0f;
        t.metrics.row_height    = 24.0f;
        t.effects.classic_bevels = true;
        list.push_back(t);
    }

    // 4. windows-98 (grey, 3D bevels, pixel/classic font)
    {
        ThemeDefinition t;
        t.id = "windows-98";
        t.name = "Windows 98 Classic";
        t.is_dark = false;
        t.font_family = "MS Sans Serif";
        t.icon_set = "classic-98";
        t.colors.background     = c("#FFFFFF");
        t.colors.surface        = c("#C0C0C0");
        t.colors.surface_alt    = c("#DFDFDF");
        t.colors.sidebar        = c("#C0C0C0");
        t.colors.toolbar        = c("#C0C0C0");
        t.colors.tab_active     = c("#DFDFDF");
        t.colors.tab_inactive   = c("#A8A8A8");
        t.colors.menu_bg        = c("#C0C0C0");
        t.colors.menu_hover     = c("#000080");
        t.colors.accent         = c("#000080");
        t.colors.accent_hover   = c("#1084D0");
        t.colors.selection_bg   = c("#00008055");
        t.colors.hover_bg       = c("#00008022");
        t.colors.text_primary   = c("#000000");
        t.colors.text_secondary = c("#202020");
        t.colors.text_muted     = c("#505050");
        t.colors.border         = c("#808080");
        t.colors.bevel_light    = c("#FFFFFF");
        t.colors.bevel_shadow   = c("#404040");
        t.metrics.corner_radius = 0.0f;
        t.metrics.menu_radius   = 0.0f;
        t.metrics.button_radius = 0.0f;
        t.metrics.row_height    = 22.0f;
        t.effects.classic_bevels = true;
        list.push_back(t);
    }

    // 5. windows-7-aero (glassy, translucent sky accents)
    {
        ThemeDefinition t;
        t.id = "windows-7-aero";
        t.name = "Windows 7 Aero";
        t.is_dark = false;
        t.font_family = "Segoe UI";
        t.colors.background     = c("#FCFDFF");
        t.colors.surface        = c("#EAF3FBE8");
        t.colors.surface_alt    = c("#DCEBFA");
        t.colors.sidebar        = c("#F1F6FC");
        t.colors.toolbar        = c("#D9ECFFDC");
        t.colors.tab_active     = c("#FFFFFF");
        t.colors.tab_inactive   = c("#CFE4FA");
        t.colors.menu_bg        = c("#F2F7FDE8");
        t.colors.menu_hover     = c("#3399FF44");
        t.colors.accent         = c("#1E88E5");
        t.colors.accent_hover   = c("#42A5F5");
        t.colors.selection_bg   = c("#3399FF38");
        t.colors.hover_bg       = c("#3399FF1C");
        t.colors.text_primary   = c("#1A2332");
        t.colors.text_secondary = c("#3F536E");
        t.colors.text_muted     = c("#6E829C");
        t.colors.border         = c("#9CC2E6");
        t.effects.glass_blur    = true;
        list.push_back(t);
    }

    // 6. macos-like (traffic light buttons, soft rounded corners)
    {
        ThemeDefinition t;
        t.id = "macos-like";
        t.name = "macOS Finder Dark";
        t.colors.background     = c("#1E1E1E");
        t.colors.surface        = c("#28282A");
        t.colors.surface_alt    = c("#323236");
        t.colors.sidebar        = c("#242426EB");
        t.colors.toolbar        = c("#2C2C2E");
        t.colors.tab_active     = c("#3A3A3C");
        t.colors.tab_inactive   = c("#232325");
        t.colors.menu_bg        = c("#2B2B2DF0");
        t.colors.menu_hover     = c("#0A84FFCC");
        t.colors.accent         = c("#0A84FF");
        t.colors.accent_hover   = c("#409CFF");
        t.colors.selection_bg   = c("#0A84FF48");
        t.colors.text_primary   = c("#F5F5F7");
        t.colors.text_secondary = c("#AEAEB2");
        t.colors.border         = c("#3D3D42");
        t.metrics.corner_radius = 10.0f;
        t.metrics.menu_radius   = 10.0f;
        t.metrics.button_radius = 7.0f;
        t.effects.traffic_lights = true;
        t.effects.glass_blur     = true;
        list.push_back(t);
    }

    // 7. cyberpunk (neon magenta/cyan, optional scanlines)
    {
        ThemeDefinition t;
        t.id = "cyberpunk";
        t.name = "Cyberpunk 2099";
        t.font_family = "Consolas";
        t.colors.background     = c("#0B0716");
        t.colors.surface        = c("#130C24");
        t.colors.surface_alt    = c("#1D1236");
        t.colors.sidebar        = c("#0E081C");
        t.colors.toolbar        = c("#150D29");
        t.colors.tab_active     = c("#251545");
        t.colors.tab_inactive   = c("#0E081C");
        t.colors.menu_bg        = c("#140B28F4");
        t.colors.menu_hover     = c("#FF007F55");
        t.colors.accent         = c("#00F0FF");
        t.colors.accent_hover   = c("#FF007F");
        t.colors.selection_bg   = c("#FF007F45");
        t.colors.hover_bg       = c("#00F0FF22");
        t.colors.text_primary   = c("#F4EEFF");
        t.colors.text_secondary = c("#00F0FF");
        t.colors.text_muted     = c("#8C6BB1");
        t.colors.border         = c("#FF007F88");
        t.metrics.corner_radius = 2.0f;
        t.effects.scanlines     = true;
        list.push_back(t);
    }

    // 8. crt-terminal (phosphor green on black, monospace, scanline overlay)
    {
        ThemeDefinition t;
        t.id = "crt-terminal";
        t.name = "CRT Phosphor Terminal";
        t.font_family = "Consolas";
        t.mono_font   = "Consolas";
        t.colors.background     = c("#050A06");
        t.colors.surface        = c("#08110A");
        t.colors.surface_alt    = c("#0D1C10");
        t.colors.sidebar        = c("#060D08");
        t.colors.toolbar        = c("#08120A");
        t.colors.tab_active     = c("#112615");
        t.colors.tab_inactive   = c("#050A06");
        t.colors.menu_bg        = c("#071109F8");
        t.colors.menu_hover     = c("#33FF6640");
        t.colors.accent         = c("#33FF66");
        t.colors.accent_hover   = c("#66FF8C");
        t.colors.selection_bg   = c("#33FF6638");
        t.colors.hover_bg       = c("#33FF6618");
        t.colors.text_primary   = c("#33FF66");
        t.colors.text_secondary = c("#24B849");
        t.colors.text_muted     = c("#16732D");
        t.colors.border         = c("#1E7A34");
        t.metrics.corner_radius = 0.0f;
        t.metrics.menu_radius   = 0.0f;
        t.metrics.button_radius = 0.0f;
        t.effects.scanlines     = true;
        list.push_back(t);
    }

    // 9. paper (warm light editorial, serif accents)
    {
        ThemeDefinition t;
        t.id = "paper";
        t.name = "Warm Paper";
        t.is_dark = false;
        t.font_family = "Georgia";
        t.colors.background     = c("#FAF6EE");
        t.colors.surface        = c("#F2ECE1");
        t.colors.surface_alt    = c("#EAE2D3");
        t.colors.sidebar        = c("#F0E9DC");
        t.colors.toolbar        = c("#F4EFE5");
        t.colors.tab_active     = c("#FAF6EE");
        t.colors.tab_inactive   = c("#E6DEC8");
        t.colors.menu_bg        = c("#FAF6EEF8");
        t.colors.menu_hover     = c("#B85D3B30");
        t.colors.accent         = c("#B85D3B");
        t.colors.accent_hover   = c("#D06E49");
        t.colors.selection_bg   = c("#B85D3B33");
        t.colors.hover_bg       = c("#2E261E10");
        t.colors.text_primary   = c("#2A241E");
        t.colors.text_secondary = c("#5E5347");
        t.colors.text_muted     = c("#8C7F70");
        t.colors.border         = c("#D8CEBE");
        list.push_back(t);
    }

    // 10. nord (arctic bluish-dark)
    {
        ThemeDefinition t;
        t.id = "nord";
        t.name = "Nord Frost";
        t.colors.background     = c("#2E3440");
        t.colors.surface        = c("#3B4252");
        t.colors.surface_alt    = c("#434C5E");
        t.colors.sidebar        = c("#292E39");
        t.colors.toolbar        = c("#333A47");
        t.colors.tab_active     = c("#434C5E");
        t.colors.tab_inactive   = c("#2E3440");
        t.colors.menu_bg        = c("#3B4252F5");
        t.colors.menu_hover     = c("#88C0D044");
        t.colors.accent         = c("#88C0D0");
        t.colors.accent_hover   = c("#8FBCBB");
        t.colors.selection_bg   = c("#88C0D03D");
        t.colors.text_primary   = c("#ECEFF4");
        t.colors.text_secondary = c("#D8DEE9");
        t.colors.text_muted     = c("#81A1C1");
        t.colors.border         = c("#4C566A");
        list.push_back(t);
    }

    // 11. gruvbox (retro warm dark)
    {
        ThemeDefinition t;
        t.id = "gruvbox";
        t.name = "Gruvbox Dark";
        t.colors.background     = c("#282828");
        t.colors.surface        = c("#32302F");
        t.colors.surface_alt    = c("#3C3836");
        t.colors.sidebar        = c("#1D2021");
        t.colors.toolbar        = c("#282828");
        t.colors.tab_active     = c("#3C3836");
        t.colors.tab_inactive   = c("#1D2021");
        t.colors.menu_bg        = c("#32302FF5");
        t.colors.menu_hover     = c("#FABD2F38");
        t.colors.accent         = c("#FE8019");
        t.colors.accent_hover   = c("#FABD2F");
        t.colors.selection_bg   = c("#FE80193B");
        t.colors.text_primary   = c("#EBDBB2");
        t.colors.text_secondary = c("#BDAE93");
        t.colors.text_muted     = c("#928374");
        t.colors.border         = c("#504945");
        list.push_back(t);
    }

    // 12. expstrap-original-1 ("ember" — warm orange accents on charcoal)
    {
        ThemeDefinition t;
        t.id = "expstrap-original-1";
        t.name = "Ember (expstrap Original)";
        t.colors.background     = c("#161517");
        t.colors.surface        = c("#201E22");
        t.colors.surface_alt    = c("#2A272D");
        t.colors.sidebar        = c("#131214");
        t.colors.toolbar        = c("#1B191D");
        t.colors.tab_active     = c("#2B2629");
        t.colors.tab_inactive   = c("#161517");
        t.colors.menu_bg        = c("#211E22F8");
        t.colors.menu_hover     = c("#FF6B2B42");
        t.colors.accent         = c("#FF6B2B");
        t.colors.accent_hover   = c("#FF8C54");
        t.colors.selection_bg   = c("#FF6B2B3A");
        t.colors.hover_bg       = c("#FF8C5418");
        t.colors.text_primary   = c("#F6F1EE");
        t.colors.text_secondary = c("#C2B5AD");
        t.colors.text_muted     = c("#857973");
        t.colors.border         = c("#383135");
        list.push_back(t);
    }

    // 13. expstrap-original-2 ("deep sea" — teal/blue, low contrast)
    {
        ThemeDefinition t;
        t.id = "expstrap-original-2";
        t.name = "Deep Sea (expstrap Original)";
        t.colors.background     = c("#0D1B22");
        t.colors.surface        = c("#12242E");
        t.colors.surface_alt    = c("#18303D");
        t.colors.sidebar        = c("#0A161C");
        t.colors.toolbar        = c("#102029");
        t.colors.tab_active     = c("#1A3544");
        t.colors.tab_inactive   = c("#0D1B22");
        t.colors.menu_bg        = c("#122530F6");
        t.colors.menu_hover     = c("#2DD4BF36");
        t.colors.accent         = c("#2DD4BF");
        t.colors.accent_hover   = c("#5EEAD4");
        t.colors.selection_bg   = c("#2DD4BF32");
        t.colors.hover_bg       = c("#5EEAD414");
        t.colors.text_primary   = c("#CDE3EC");
        t.colors.text_secondary = c("#8EB2C2");
        t.colors.text_muted     = c("#5B7F91");
        t.colors.border         = c("#214050");
        list.push_back(t);
    }

    return list;
}

} // namespace expstrap::core
