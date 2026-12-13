#include "jarvis_lcd_display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "board.h"
#include "settings.h"
#include <material_symbols.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#define TAG "SgVisualDisplay"

// A LAB SG Edition Brand Palette ("Layers": Trust Blue #01479D & Deep Navy #022A65)
#define COLOR_BG            lv_color_hex(0x000000) // Pure obsidian black for seamless glowing visuals
#define COLOR_CYAN_PRIMARY  lv_color_hex(0x3B9EFF) // Luminous A LAB Trust Blue (high-contrast HUD text)
#define COLOR_CYAN_MID      lv_color_hex(0x01479D) // Official A LAB Trust Blue (#01479D)
#define COLOR_ALAB_NAVY     lv_color_hex(0x022A65) // Official A LAB Deep Navy (#022A65)
#define COLOR_GOLD_ACTION   lv_color_hex(0xFFB700) // Highlight gold for notifications

namespace {

inline uint16_t PackRgb565(int r, int g, int b) {
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

}  // namespace

JarvisLcdDisplay::JarvisLcdDisplay(esp_lcd_panel_io_handle_t io_handle,
                                   esp_lcd_panel_handle_t panel_handle,
                                   int width,
                                   int height,
                                   int offset_x,
                                   int offset_y,
                                   bool mirror_x,
                                   bool mirror_y,
                                   bool swap_xy)
    : SpiLcdDisplay(io_handle, panel_handle, width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy) {
    current_theme_ = LvglThemeManager::GetInstance().GetTheme("dark");

    // Load saved visual style from NVS
    Settings settings("display", false);
    std::string saved = settings.GetString("visual_style", "halo");
    visual_style_ = ParseVisualStyle(saved);
}

JarvisLcdDisplay::~JarvisLcdDisplay() {
    if (anim_timer_ != nullptr) {
        lv_timer_delete(anim_timer_);
        anim_timer_ = nullptr;
    }
    if (canvas_buf_ != nullptr) {
        heap_caps_free(canvas_buf_);
        canvas_buf_ = nullptr;
    }
    if (dist2_lut_ != nullptr) {
        heap_caps_free(dist2_lut_);
        dist2_lut_ = nullptr;
    }
    if (angle_lut_ != nullptr) {
        heap_caps_free(angle_lut_);
        angle_lut_ = nullptr;
    }
}

JarvisLcdDisplay::VisualStyle JarvisLcdDisplay::ParseVisualStyle(const std::string& name) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
    if (lower == "vortex" || lower == "plasma" || lower == "plasma_vortex") {
        return VisualStyle::kVortex;
    }
    if (lower == "wave" || lower == "waveform" || lower == "sonic" || lower == "sonic_wave") {
        return VisualStyle::kWave;
    }
    if (lower == "orb" || lower == "pulse" || lower == "strata" || lower == "alab_pulse") {
        return VisualStyle::kOrb;
    }
    return VisualStyle::kHalo;
}

std::string JarvisLcdDisplay::VisualStyleToString(VisualStyle style) {
    switch (style) {
        case VisualStyle::kVortex: return "vortex";
        case VisualStyle::kWave:   return "wave";
        case VisualStyle::kOrb:    return "orb";
        case VisualStyle::kHalo:
        default:                   return "halo";
    }
}

void JarvisLcdDisplay::SetVisualStyle(const std::string& style) {
    VisualStyle parsed = ParseVisualStyle(style);
    std::string canonical = VisualStyleToString(parsed);
    {
        DisplayLockGuard lock(this);
        visual_style_ = parsed;
    }
    Settings settings("display", true);
    settings.SetString("visual_style", canonical);
    ESP_LOGI(TAG, "UI visual style set to: %s", canonical.c_str());
}

std::string JarvisLcdDisplay::GetVisualStyle() const {
    return VisualStyleToString(visual_style_);
}

void JarvisLcdDisplay::InitVisualTables() {
    const size_t pixels = static_cast<size_t>(kCanvasSize) * static_cast<size_t>(kCanvasSize);
    canvas_buf_ = static_cast<uint16_t*>(heap_caps_calloc(pixels, sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (canvas_buf_ == nullptr) {
        canvas_buf_ = static_cast<uint16_t*>(heap_caps_calloc(pixels, sizeof(uint16_t), MALLOC_CAP_DEFAULT));
    }

    dist2_lut_ = static_cast<uint8_t*>(heap_caps_malloc(pixels, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    angle_lut_ = static_cast<uint8_t*>(heap_caps_malloc(pixels, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));

    for (int i = 0; i < 256; ++i) {
        sin_lut_[i] = static_cast<int16_t>(std::round(std::sin(i * kTwoPi / 256.0f) * 256.0f));
    }

    // Tight brilliant plasma rim + wide volumetric Trust Blue outer bloom
    for (int d = 0; d < 64; ++d) {
        float x = static_cast<float>(d);
        float core = std::exp(-(x * x) / 14.0f);   // Sharp bright rim (~2px half-width in dist2 units)
        float wide = std::exp(-(x * x) / 340.0f);  // Soft outer volumetric bloom
        glow_core_lut_[d] = static_cast<uint8_t>(std::min(255.0f, core * 255.0f));
        glow_wide_lut_[d] = static_cast<uint8_t>(std::min(255.0f, wide * 255.0f));
    }

    if (dist2_lut_ != nullptr && angle_lut_ != nullptr) {
        const float half = (kCanvasSize - 1) * 0.5f;
        for (int y = 0; y < kCanvasSize; ++y) {
            float dy = y - half;
            for (int x = 0; x < kCanvasSize; ++x) {
                float dx = x - half;
                float r2 = std::sqrt(dx * dx + dy * dy) * 2.0f;
                int r2_int = static_cast<int>(r2 + 0.5f);
                if (r2_int > 255) r2_int = 255;
                dist2_lut_[y * kCanvasSize + x] = static_cast<uint8_t>(r2_int);

                float ang = std::atan2(dy, dx);  // -pi..pi
                if (ang < 0.0f) ang += kTwoPi;
                int ang_idx = static_cast<int>(ang * (256.0f / kTwoPi)) & 0xFF;
                angle_lut_[y * kCanvasSize + x] = static_cast<uint8_t>(ang_idx);
            }
        }
    }

    // Deterministic orbital stardust particles
    uint32_t seed = 0x5A17A1AB;
    auto next_rand = [&seed]() -> float {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f;
    };
    for (int i = 0; i < kParticleCount; ++i) {
        particles_[i].angle = (static_cast<float>(i) / kParticleCount) * kTwoPi + next_rand() * 0.25f;
        particles_[i].speed = (0.35f + next_rand() * 0.85f) * ((i % 3 == 0) ? -1.0f : 1.0f);
        particles_[i].radius_offset = -5.5f + next_rand() * 14.0f;
        particles_[i].phase = next_rand() * kTwoPi;
        particles_[i].size = (i % 6 == 0) ? 2 : 1;
        particles_[i].brightness = static_cast<uint8_t>(145 + next_rand() * 110);
    }
}

void JarvisLcdDisplay::SetupUI() {
    // 1. Initialize base display components
    SpiLcdDisplay::SetupUI();
    DisplayLockGuard lock(this);

    auto screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    // 2. Ensure container uses pure black background
    if (container_ != nullptr) {
        lv_obj_set_style_bg_color(container_, COLOR_BG, 0);
        lv_obj_set_style_bg_opa(container_, LV_OPA_COVER, 0);
    }

    // 3. Hide cartoon emojis and preview image
    if (emoji_box_ != nullptr) {
        lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
    }
    if (emoji_label_ != nullptr) {
        lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (emoji_image_ != nullptr) {
        lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);
    }
    if (preview_image_ != nullptr) {
        lv_obj_add_flag(preview_image_, LV_OBJ_FLAG_HIDDEN);
    }

    // 4. Style top bar & status bar with A LAB Trust Blue accents
    if (top_bar_ != nullptr) {
        lv_obj_set_style_bg_opa(top_bar_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_top(top_bar_, 4, 0);
        lv_obj_set_style_pad_left(top_bar_, 10, 0);
        lv_obj_set_style_pad_right(top_bar_, 10, 0);
    }
    if (status_bar_ != nullptr) {
        lv_obj_set_style_bg_opa(status_bar_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_top(status_bar_, 2, 0);
        lv_obj_set_style_pad_bottom(status_bar_, 4, 0);
        lv_obj_set_height(status_bar_, 28);
        lv_obj_align(status_bar_, LV_ALIGN_BOTTOM_MID, 0, -2);
    }
    if (status_label_ != nullptr) {
        lv_obj_set_style_text_color(status_label_, COLOR_CYAN_PRIMARY, 0);
        lv_obj_set_width(status_label_, LV_HOR_RES - 24);
        lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(status_label_, LV_ALIGN_CENTER, 0, 0);
    }
    if (notification_label_ != nullptr) {
        lv_obj_set_style_text_color(notification_label_, COLOR_GOLD_ACTION, 0);
        lv_obj_set_width(notification_label_, LV_HOR_RES - 24);
        lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(notification_label_, LV_ALIGN_CENTER, 0, 0);
    }
    if (network_label_ != nullptr) {
        lv_obj_set_style_text_color(network_label_, COLOR_CYAN_PRIMARY, 0);
    }
    if (battery_label_ != nullptr) {
        lv_obj_set_style_text_color(battery_label_, COLOR_CYAN_PRIMARY, 0);
    }
    if (mute_label_ != nullptr) {
        lv_obj_set_style_text_color(mute_label_, COLOR_CYAN_PRIMARY, 0);
    }

    // 4b. Compact Inline Environmental Telemetry (next to Battery icon in top bar)
    {
        auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);
        auto icon_font = lvgl_theme ? lvgl_theme->icon_font()->font() : nullptr;

        lv_obj_t* env_parent = (battery_label_ != nullptr) ? lv_obj_get_parent(battery_label_) : top_bar_;
        if (env_parent == nullptr) {
            env_parent = screen;
        }

        env_container_ = lv_obj_create(env_parent);
        lv_obj_set_size(env_container_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(env_container_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(env_container_, 0, 0);
        lv_obj_set_style_pad_all(env_container_, 0, 0);
        lv_obj_set_style_pad_column(env_container_, 2, 0);
        lv_obj_set_style_margin_right(env_container_, 6, 0);
        lv_obj_set_flex_flow(env_container_, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(env_container_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_scrollbar_mode(env_container_, LV_SCROLLBAR_MODE_OFF);
        if (battery_label_ != nullptr && env_parent == lv_obj_get_parent(battery_label_)) {
            // Place immediately to the left of mute/battery icons
            lv_obj_move_to_index(env_container_, 0);
        }

        env_icon_label_ = lv_label_create(env_container_);
        lv_label_set_text(env_icon_label_, MATERIAL_SYMBOLS_DEVICE_THERMOSTAT);
        if (icon_font) {
            lv_obj_set_style_text_font(env_icon_label_, icon_font, 0);
        }
        lv_obj_set_style_text_color(env_icon_label_, COLOR_CYAN_PRIMARY, 0);

        env_text_label_ = lv_label_create(env_container_);
        lv_label_set_text(env_text_label_, "");
        lv_obj_set_style_text_font(env_text_label_, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(env_text_label_, COLOR_CYAN_PRIMARY, 0);

        lv_obj_add_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
    }

    // 5. Style bottom bar for subtitles / chat text (positioned cleanly above bottom-center status bar)
    if (bottom_bar_ != nullptr) {
        lv_obj_set_width(bottom_bar_, LV_HOR_RES - 16);
        lv_obj_set_style_bg_color(bottom_bar_, COLOR_ALAB_NAVY, 0);
        lv_obj_set_style_bg_opa(bottom_bar_, LV_OPA_70, 0);
        lv_obj_set_style_border_color(bottom_bar_, COLOR_CYAN_MID, 0);
        lv_obj_set_style_border_width(bottom_bar_, 1, 0);
        lv_obj_set_style_radius(bottom_bar_, 6, 0);
        lv_obj_align(bottom_bar_, LV_ALIGN_BOTTOM_MID, 0, -32);
    }
    if (chat_message_label_ != nullptr) {
        lv_obj_set_width(chat_message_label_, LV_HOR_RES - 32);
        lv_obj_set_style_text_color(chat_message_label_, lv_color_hex(0xF0F7FF), 0);
    }

    // 6. Initialize Procedural AI Visual Canvas (centered full-space 180x180)
    InitVisualTables();
    if (canvas_buf_ != nullptr) {
        visual_canvas_ = lv_canvas_create(screen);
        lv_canvas_set_buffer(visual_canvas_, canvas_buf_, kCanvasSize, kCanvasSize, LV_COLOR_FORMAT_RGB565);
        lv_obj_align(visual_canvas_, LV_ALIGN_CENTER, 0, -8);
        lv_obj_clear_flag(visual_canvas_, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_scrollbar_mode(visual_canvas_, LV_SCROLLBAR_MODE_OFF);
        // Keep top bar, status bar, and bottom bar above the canvas
        if (top_bar_ != nullptr) lv_obj_move_foreground(top_bar_);
        if (status_bar_ != nullptr) lv_obj_move_foreground(status_bar_);
        if (bottom_bar_ != nullptr) lv_obj_move_foreground(bottom_bar_);
    }

    // 7. Start smooth 40ms (25 fps) visual shader timer
    anim_timer_ = lv_timer_create(AnimTimerCb, 40, this);
    ESP_LOGI(TAG, "A LAB SG Edition AI Visual Display initialized (style=%s)", GetVisualStyle().c_str());
}

void JarvisLcdDisplay::SetTheme(Theme* theme) {
    SpiLcdDisplay::SetTheme(theme);

    DisplayLockGuard lock(this);
    auto lvgl_theme = static_cast<LvglTheme*>(theme);
    if (lvgl_theme != nullptr) {
        if (env_icon_label_ != nullptr && lvgl_theme->icon_font() != nullptr) {
            lv_obj_set_style_text_font(env_icon_label_, lvgl_theme->icon_font()->font(), 0);
            lv_obj_set_style_text_color(env_icon_label_, COLOR_CYAN_PRIMARY, 0);
        }
        if (env_text_label_ != nullptr) {
            lv_obj_set_style_text_font(env_text_label_, &lv_font_montserrat_14, 0);
            lv_obj_set_style_text_color(env_text_label_, COLOR_CYAN_PRIMARY, 0);
        }
    }
}

void JarvisLcdDisplay::AnimTimerCb(lv_timer_t* timer) {
    auto self = static_cast<JarvisLcdDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->UpdateAnimation();
    }
}

void JarvisLcdDisplay::DrawAdditivePixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (x < 0 || x >= kCanvasSize || y < 0 || y >= kCanvasSize) {
        return;
    }
    uint16_t& dst = canvas_buf_[y * kCanvasSize + x];
    int dr = ((dst >> 11) & 0x1F) << 3;
    int dg = ((dst >> 5) & 0x3F) << 2;
    int db = (dst & 0x1F) << 3;
    dst = PackRgb565(dr + r, dg + g, db + b);
}

void JarvisLcdDisplay::DrawAdditiveGlowDot(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b) {
    for (int dy = -radius; dy <= radius; ++dy) {
        int py = cy + dy;
        if (py < 0 || py >= kCanvasSize) continue;
        for (int dx = -radius; dx <= radius; ++dx) {
            int px = cx + dx;
            if (px < 0 || px >= kCanvasSize) continue;
            int d2 = dx * dx + dy * dy;
            int max_d2 = radius * radius + 1;
            if (d2 > max_d2) continue;
            int weight = 256 - (d2 * 240) / max_d2;
            if (weight <= 0) continue;
            DrawAdditivePixel(px, py,
                              static_cast<uint8_t>((r * weight) >> 8),
                              static_cast<uint8_t>((g * weight) >> 8),
                              static_cast<uint8_t>((b * weight) >> 8));
        }
    }
}

void JarvisLcdDisplay::RenderHaloFrame() {
    if (canvas_buf_ == nullptr || dist2_lut_ == nullptr || angle_lut_ == nullptr) {
        return;
    }

    // Breathing ring radius (half-pixel units: 106 => 53 px radius on 180x180 canvas)
    const float breath = std::sin(time_sec_ * (1.8f + energy_ * 3.0f)) * (2.2f + energy_ * 3.6f);
    const float base_r2 = 104.0f + energy_ * 7.0f + breath;

    // 1D angular profile: directional white-cyan crest + violet underside + harmonic speech ripples
    uint8_t ring_r2[256];
    uint8_t crest_w[256];
    uint8_t violet_w[256];
    uint8_t facet_w[256];

    const int crest_idx = static_cast<int>(crest_angle_) & 0xFF;
    const float t_speak = time_sec_ * 5.2f;
    const bool is_speaking = (current_state_ == kStateSpeaking);
    const bool is_listening = (current_state_ == kStateListening);

    for (int a = 0; a < 256; ++a) {
        // Directional crest centered at crest_idx (top-arc highlight like AI Visual Sample.gif)
        int da = (a - crest_idx) & 0xFF;
        // cos(da) via sin_lut_[(da + 64) & 0xFF] in [-256..256]
        int c1 = sin_lut_[(da + 64) & 0xFF];
        int norm = (c1 + 256) >> 1;  // 0..256
        // Sharpen crest highlight (power ~2.5)
        int sq = (norm * norm) >> 8;
        int cr = (sq * norm) >> 8;
        crest_w[a] = static_cast<uint8_t>(std::min(255, cr));

        // Opposite underside violet-indigo tint
        int opp = 256 - norm;
        int v = (opp * opp) >> 8;
        violet_w[a] = static_cast<uint8_t>(std::min(255, (v * 210) >> 8));

        // Subtle radius ripple (calm in standby, lively harmonic waves while speaking/listening)
        float ripple = 0.0f;
        if (is_speaking) {
            float rad = a * (kTwoPi / 256.0f);
            ripple = std::sin(rad * 3.0f + t_speak) * 3.4f +
                     std::sin(rad * 5.0f - t_speak * 1.4f) * 2.2f +
                     std::cos(rad * 2.0f + t_speak * 0.7f) * 1.8f;
        } else if (is_listening) {
            float rad = a * (kTwoPi / 256.0f);
            ripple = std::sin(rad * 4.0f + time_sec_ * 3.6f) * 1.8f;
        } else {
            // Very gentle organic plasma drift
            int w1 = sin_lut_[(a * 2 + static_cast<int>(time_sec_ * 18.0f)) & 0xFF];
            ripple = (w1 * 1.1f) / 256.0f;
        }
        int r_val = static_cast<int>(base_r2 + ripple);
        if (r_val < 64) r_val = 64;
        if (r_val > 146) r_val = 146;
        ring_r2[a] = static_cast<uint8_t>(r_val);

        // Subtle inner-rim micro-shimmer on left/right sides (inspired by frame 187 of sample GIF)
        int side = std::abs(sin_lut_[(a + 64) & 0xFF]);  // 256 at left/right, 0 at top/bottom
        int sparkle = (sin_lut_[(a * 11 + static_cast<int>(time_sec_ * 42.0f)) & 0xFF] + 256) >> 1;
        facet_w[a] = static_cast<uint8_t>((((side * side) >> 8) * sparkle) >> 9);
    }

    const int energy_boost = static_cast<int>(energy_ * 70.0f);
    const size_t total = static_cast<size_t>(kCanvasSize) * static_cast<size_t>(kCanvasSize);

    for (size_t i = 0; i < total; ++i) {
        const uint8_t d2 = dist2_lut_[i];
        const uint8_t ang = angle_lut_[i];
        const int target_r2 = ring_r2[ang];
        const int diff = static_cast<int>(d2) - target_r2;
        const int adiff = diff < 0 ? -diff : diff;

        if (adiff >= 56) {
            canvas_buf_[i] = 0;
            continue;
        }

        const int core = glow_core_lut_[adiff];
        const int wide = glow_wide_lut_[adiff];
        const int cr = crest_w[ang];
        const int vw = violet_w[ang];

        // Volumetric bloom intensity stronger on the bright crest arc, deeper on the underside
        const int rim_gain = 115 + ((cr * 140) >> 8) + energy_boost;
        const int c_scaled = (core * rim_gain) >> 8;
        const int w_scaled = (wide * (95 + ((cr * 115) >> 8) + (energy_boost >> 1))) >> 8;

        // Core plasma ring colors: A LAB Trust Blue (#01479D) -> Electric Blue -> Hot Ice-White crest
        int r = ((w_scaled * 18) >> 8) + ((c_scaled * (45 + ((cr * 210) >> 8))) >> 8) + ((w_scaled * vw * 85) >> 16);
        int g = ((w_scaled * 82) >> 8) + ((c_scaled * (130 + ((cr * 125) >> 8))) >> 8) + ((w_scaled * vw * 25) >> 16);
        int b = ((w_scaled * 215) >> 8) + ((c_scaled * 255) >> 8) + ((w_scaled * vw * 120) >> 16);

        // Delicate inner geometric shimmer band just inside the luminous halo
        if (diff < -6 && diff > -24 && facet_w[ang] > 85) {
            int band = 18 - std::abs(diff + 15);
            if (band > 0) {
                int f = (facet_w[ang] * band) >> 4;
                r += f >> 3;
                g += f >> 2;
                b += f >> 1;
            }
        }

        // Keep central void clean and serene
        if (d2 < 46) {
            int fade = d2 * d2 / (46 * 46 / 16 + 1);
            if (fade > 16) fade = 16;
            r = (r * fade) >> 4;
            g = (g * fade) >> 4;
            b = (b * fade) >> 4;
        }

        canvas_buf_[i] = PackRgb565(r, g, b);
    }

    // Stamp sparkling orbiting micro-particles along the luminous halo
    const float half = kCanvasSize * 0.5f;
    for (int p = 0; p < kParticleCount; ++p) {
        const auto& pt = particles_[p];
        float ang = pt.angle + time_sec_ * pt.speed * (0.45f + energy_ * 1.15f);
        float twinkle = 0.45f + 0.55f * std::sin(time_sec_ * 3.8f + pt.phase);
        float rad = (base_r2 * 0.5f) + pt.radius_offset * (0.65f + 0.35f * std::sin(time_sec_ * 1.4f + pt.phase));
        int px = static_cast<int>(half + std::cos(ang) * rad);
        int py = static_cast<int>(half + std::sin(ang) * rad);

        uint8_t br = static_cast<uint8_t>(pt.brightness * twinkle);
        DrawAdditiveGlowDot(px, py, pt.size + 1,
                            static_cast<uint8_t>((br * 190) >> 8),
                            static_cast<uint8_t>((br * 230) >> 8),
                            br);
        DrawAdditivePixel(px, py, br, br, 255);
    }
}

void JarvisLcdDisplay::RenderVortexFrame() {
    if (canvas_buf_ == nullptr) return;
    memset(canvas_buf_, 0, static_cast<size_t>(kCanvasSize) * kCanvasSize * sizeof(uint16_t));

    // Inspired by frame 000 of AI Visual Sample.gif: tilted 3D swirling luminous plasma ellipses
    const float cx = kCanvasSize * 0.5f;
    const float cy = kCanvasSize * 0.5f;
    const float speed = 0.85f + energy_ * 1.85f;
    const float base_tilt = -0.55f + std::sin(time_sec_ * 0.45f) * 0.22f;

    // 4 intertwined glowing orbital ribbons
    constexpr int kRibbons = 4;
    constexpr int kSteps = 120;
    for (int rib = 0; rib < kRibbons; ++rib) {
        float rib_f = static_cast<float>(rib);
        float tilt = base_tilt + (rib_f - 1.5f) * 0.14f + std::sin(time_sec_ * 0.7f + rib_f) * 0.08f;
        float ct = std::cos(tilt);
        float st = std::sin(tilt);
        float rx = 58.0f + rib_f * 4.0f + std::sin(time_sec_ * 1.7f + rib_f) * (2.2f + energy_ * 4.5f);
        float ry = 36.0f + rib_f * 2.5f + std::cos(time_sec_ * 1.3f + rib_f) * (2.8f + energy_ * 4.0f);
        float phase = time_sec_ * speed * (1.0f + rib_f * 0.18f) + rib_f * 1.57f;

        for (int s = 0; s < kSteps; ++s) {
            float theta = (static_cast<float>(s) / kSteps) * kTwoPi;
            float lx = std::cos(theta) * rx;
            float ly = std::sin(theta) * ry;
            int px = static_cast<int>(cx + lx * ct - ly * st);
            int py = static_cast<int>(cy + lx * st + ly * ct);

            // Traveling bright plasma streak along each ribbon
            float glow = 0.30f + 0.70f * std::pow(0.5f + 0.5f * std::cos(theta - phase), 2.2f);
            float depth = 0.55f + 0.45f * std::sin(theta);  // Subtle 3D front/back depth
            float intensity = glow * depth * (0.72f + energy_ * 0.35f);

            uint8_t r = static_cast<uint8_t>(std::min(255.0f, intensity * (rib == 0 ? 195.0f : 60.0f)));
            uint8_t g = static_cast<uint8_t>(std::min(255.0f, intensity * (rib == 0 ? 235.0f : 145.0f)));
            uint8_t b = static_cast<uint8_t>(std::min(255.0f, intensity * 255.0f));

            DrawAdditiveGlowDot(px, py, (rib == 0) ? 2 : 1, r, g, b);
        }
    }

    // Orbiting stardust around the tilted vortex
    float ct = std::cos(base_tilt);
    float st = std::sin(base_tilt);
    for (int p = 0; p < kParticleCount; ++p) {
        const auto& pt = particles_[p];
        float ang = pt.angle + time_sec_ * pt.speed * (0.7f + energy_ * 1.4f);
        float lx = std::cos(ang) * (62.0f + pt.radius_offset);
        float ly = std::sin(ang) * (40.0f + pt.radius_offset * 0.7f);
        int px = static_cast<int>(cx + lx * ct - ly * st);
        int py = static_cast<int>(cy + lx * st + ly * ct);
        float tw = 0.45f + 0.55f * std::sin(time_sec_ * 4.5f + pt.phase);
        uint8_t br = static_cast<uint8_t>(pt.brightness * tw);
        DrawAdditiveGlowDot(px, py, pt.size,
                            static_cast<uint8_t>((br * 195) >> 8),
                            static_cast<uint8_t>((br * 230) >> 8),
                            br);
    }
}

void JarvisLcdDisplay::RenderWaveFrame() {
    if (canvas_buf_ == nullptr) return;
    memset(canvas_buf_, 0, static_cast<size_t>(kCanvasSize) * kCanvasSize * sizeof(uint16_t));

    // 4 layered glowing harmonic AI voice ribbons
    struct RibbonSpec {
        float freq;
        float speed;
        float amp;
        uint8_t r, g, b;
    };
    const RibbonSpec ribbons[4] = {
        {2.2f, 2.2f, 32.0f,  16,  92, 225},  // A LAB Trust Blue
        {3.1f, -2.9f, 25.0f, 45, 160, 255},  // Luminous Electric Blue
        {4.3f, 3.7f, 19.0f, 150, 228, 255},  // Crisp Ice Cyan Core
        {1.7f, -1.6f, 27.0f, 95,  65, 225},  // Subtle Indigo-Violet Accent
    };

    const float cy = kCanvasSize * 0.5f;
    const float amp_scale = 0.28f + energy_ * 0.92f;

    for (int rib = 0; rib < 4; ++rib) {
        const auto& rb = ribbons[rib];
        for (int x = 6; x < kCanvasSize - 6; ++x) {
            float u = static_cast<float>(x - 6) / static_cast<float>(kCanvasSize - 12);  // 0..1
            // Smooth Hann window envelope so waves taper cleanly at left/right edges
            float env = std::sin(u * kPi);
            env = env * env;
            float y_off = std::sin(u * kTwoPi * rb.freq + time_sec_ * rb.speed) * rb.amp * amp_scale * env;
            int py = static_cast<int>(cy + y_off);

            // Soft vertical glow around the ribbon
            for (int dy = -6; dy <= 6; ++dy) {
                int y = py + dy;
                if (y < 0 || y >= kCanvasSize) continue;
                int falloff = 256 - (std::abs(dy) * 38);
                if (falloff <= 0) continue;
                int w = (falloff * falloff) >> 8;
                DrawAdditivePixel(x, y,
                                  static_cast<uint8_t>((rb.r * w) >> 8),
                                  static_cast<uint8_t>((rb.g * w) >> 8),
                                  static_cast<uint8_t>((rb.b * w) >> 8));
            }
        }
    }

    // Subtle floating sparks along the centerline
    for (int p = 0; p < 12; ++p) {
        const auto& pt = particles_[p];
        float u = std::fmod(pt.phase / kTwoPi + time_sec_ * (0.12f + energy_ * 0.25f), 1.0f);
        int px = 14 + static_cast<int>(u * (kCanvasSize - 28));
        float env = std::sin(u * kPi);
        int py = static_cast<int>(cy + std::sin(u * kTwoPi * 2.5f + time_sec_ * 3.0f + pt.phase) * 18.0f * amp_scale * env);
        uint8_t br = static_cast<uint8_t>(180 * env);
        DrawAdditiveGlowDot(px, py, 1, static_cast<uint8_t>((br * 180) >> 8), static_cast<uint8_t>((br * 230) >> 8), br);
    }
}

void JarvisLcdDisplay::RenderOrbFrame() {
    if (canvas_buf_ == nullptr || dist2_lut_ == nullptr || angle_lut_ == nullptr) return;

    // A LAB Pulse: radiant Trust Blue energy orb + expanding concentric sonar rings + 3 strata highlights
    const float pulse_speed = 0.65f + energy_ * 1.15f;
    const float wave1 = std::fmod(time_sec_ * pulse_speed, 1.0f);
    const float wave2 = std::fmod(time_sec_ * pulse_speed + 0.5f, 1.0f);
    const int ring1_r2 = 48 + static_cast<int>(wave1 * 108.0f);
    const int ring2_r2 = 48 + static_cast<int>(wave2 * 108.0f);
    const int ring1_alpha = static_cast<int>((1.0f - wave1) * (135.0f + energy_ * 115.0f));
    const int ring2_alpha = static_cast<int>((1.0f - wave2) * (135.0f + energy_ * 115.0f));
    const float core_breath = 48.0f + std::sin(time_sec_ * (2.4f + energy_ * 3.5f)) * (4.0f + energy_ * 5.0f);

    const int half = kCanvasSize / 2;
    for (int y = 0; y < kCanvasSize; ++y) {
        const int dy = y - half;
        // 3 gentle curved strata bands inside the core orb (inspired by A LAB "Layers")
        const bool in_strata_gap = (std::abs(dy + 9) <= 1) || (std::abs(dy - 9) <= 1);
        for (int x = 0; x < kCanvasSize; ++x) {
            const size_t idx = static_cast<size_t>(y) * kCanvasSize + x;
            const int d2 = dist2_lut_[idx];

            int r = 0, g = 0, b = 0;

            // Core glowing Trust Blue orb
            if (d2 < 96) {
                float norm = static_cast<float>(d2) / core_breath;
                float orb = std::exp(-(norm * norm) * 1.35f);
                int oi = static_cast<int>(orb * (215.0f + energy_ * 40.0f));
                if (in_strata_gap && d2 < static_cast<int>(core_breath * 0.85f)) {
                    oi = (oi * 40) >> 8;  // Crisp A LAB 3-layer silhouette inside core
                }
                r += (oi * 38) >> 8;
                g += (oi * 135) >> 8;
                b += oi;
                // Bright inner center
                if (norm < 0.55f && !in_strata_gap) {
                    int hot = static_cast<int>((0.55f - norm) * 260.0f);
                    r += hot >> 1;
                    g += (hot * 3) >> 2;
                    b += hot;
                }
            }

            // Expanding sonar ring 1
            int ad1 = std::abs(d2 - ring1_r2);
            if (ad1 < 22) {
                int g1 = (glow_core_lut_[ad1] * ring1_alpha) >> 8;
                r += (g1 * 70) >> 8;
                g += (g1 * 175) >> 8;
                b += g1;
            }

            // Expanding sonar ring 2
            int ad2 = std::abs(d2 - ring2_r2);
            if (ad2 < 22) {
                int g2 = (glow_core_lut_[ad2] * ring2_alpha) >> 8;
                r += (g2 * 50) >> 8;
                g += (g2 * 145) >> 8;
                b += g2;
            }

            canvas_buf_[idx] = PackRgb565(r, g, b);
        }
    }
}

void JarvisLcdDisplay::UpdateAnimation() {
    if (visual_canvas_ == nullptr || canvas_buf_ == nullptr) {
        return;
    }

    // Advance time & smooth state transitions
    constexpr float dt = 0.04f;  // 40 ms
    time_sec_ += dt;
    if (time_sec_ > 3600.0f) {
        time_sec_ -= 3600.0f;
    }

    float crest_speed = 18.0f;  // LUT units per second (256 = full orbit)
    switch (current_state_) {
        case kStateListening:
            target_energy_ = 0.65f;
            crest_speed = 58.0f;
            break;
        case kStateThinking:
            target_energy_ = 0.85f;
            crest_speed = 92.0f;
            break;
        case kStateSpeaking:
            target_energy_ = 0.95f;
            crest_speed = 42.0f;
            break;
        case kStateAction:
            target_energy_ = 1.0f;
            crest_speed = 76.0f;
            break;
        case kStateStandby:
        default:
            target_energy_ = 0.12f;
            crest_speed = 14.0f;
            break;
    }

    energy_ += (target_energy_ - energy_) * 0.14f;
    crest_angle_ = std::fmod(crest_angle_ + crest_speed * dt, 256.0f);

    if (current_state_ == kStateAction && action_counter_ > 0) {
        if (--action_counter_ == 0) {
            SetJarvisState(kStateStandby);
        }
    }

    // Render active visual style (in SG Halo mode, Thinking briefly shifts into dynamic vortex swirl!)
    if (visual_style_ == VisualStyle::kHalo && current_state_ == kStateThinking) {
        RenderVortexFrame();
    } else {
        switch (visual_style_) {
            case VisualStyle::kVortex:
                RenderVortexFrame();
                break;
            case VisualStyle::kWave:
                RenderWaveFrame();
                break;
            case VisualStyle::kOrb:
                RenderOrbFrame();
                break;
            case VisualStyle::kHalo:
            default:
                RenderHaloFrame();
                break;
        }
    }

    lv_obj_invalidate(visual_canvas_);
}

void JarvisLcdDisplay::SetJarvisState(JarvisState state) {
    if (current_state_ == state && state != kStateAction) return;
    current_state_ = state;
}

void JarvisLcdDisplay::SetStatus(const char* status) {
    SpiLcdDisplay::SetStatus(status);
    DisplayLockGuard lock(this);

    if (status == nullptr) return;

    std::string s(status);
    std::string lower;
    lower.resize(s.size());
    std::transform(s.begin(), s.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });

    if (lower.find("listening") != std::string::npos || lower.find("wake") != std::string::npos) {
        SetJarvisState(kStateListening);
    } else if (lower.find("thinking") != std::string::npos || lower.find("analyz") != std::string::npos) {
        SetJarvisState(kStateThinking);
    } else if (lower.find("speaking") != std::string::npos || lower.find("voice") != std::string::npos) {
        SetJarvisState(kStateSpeaking);
    } else if (lower.find("idle") != std::string::npos || lower.find("standby") != std::string::npos) {
        SetJarvisState(kStateStandby);
    }
}

void JarvisLcdDisplay::SetEmotion(const char* emotion) {
    DisplayLockGuard lock(this);
    if (emotion == nullptr) return;

    if (strcmp(emotion, "thinking") == 0) {
        SetJarvisState(kStateThinking);
    } else if (strcmp(emotion, "happy") == 0 || strcmp(emotion, "excited") == 0) {
        SetJarvisState(kStateSpeaking);
    }
}

void JarvisLcdDisplay::SetChatMessage(const char* role, const char* content) {
    SpiLcdDisplay::SetChatMessage(role, content);
    DisplayLockGuard lock(this);

    if (content == nullptr || strlen(content) == 0) return;

    if (strcmp(role, "assistant") == 0) {
        SetJarvisState(kStateSpeaking);
    } else if (strcmp(role, "user") == 0) {
        SetJarvisState(kStateListening);

        // Temperature calibration intent in user speech
        std::string text(content);
        std::transform(text.begin(), text.end(), text.begin(), ::tolower);
        bool has_calib = (text.find("calibrat") != std::string::npos ||
                          text.find("temperature is") != std::string::npos ||
                          text.find("temp is") != std::string::npos ||
                          text.find("room temp") != std::string::npos ||
                          text.find("set temp") != std::string::npos ||
                          text.find("actual temp") != std::string::npos ||
                          text.find("degrees") != std::string::npos ||
                          text.find("degree") != std::string::npos ||
                          text.find("温度是") != std::string::npos ||
                          text.find("校准温度") != std::string::npos);

        if (has_calib) {
            const char* p = text.c_str();
            while (*p) {
                if ((*p >= '0' && *p <= '9') || (*p == '-' && *(p + 1) >= '0' && *(p + 1) <= '9')) {
                    char* end = nullptr;
                    float val = strtof(p, &end);
                    if (end != p && val >= -30.0f && val <= 70.0f) {
                        ESP_LOGI(TAG, "Speech triggered temperature calibration: %.1f C", val);
                        if (Board::GetInstance().CalibrateTemperature(val)) {
                            char hud_msg[32];
                            snprintf(hud_msg, sizeof(hud_msg), "CALIB: %.1f°C", val);
                            ShowNotification(hud_msg, 3500);
                        }
                        break;
                    }
                    p = end;
                } else {
                    p++;
                }
            }
        }
    }
}

void JarvisLcdDisplay::UpdateStatusBar(bool update_all) {
    SpiLcdDisplay::UpdateStatusBar(update_all);

    DisplayLockGuard lock(this);
    if (env_container_ == nullptr || env_text_label_ == nullptr) {
        return;
    }

    auto& board = Board::GetInstance();
    float temp = 0.0f, hum = 0.0f;
    if (board.GetEnvironment(temp, hum)) {
        char buf[32];
        if (hum > 0.0f) {
            snprintf(buf, sizeof(buf), "%.0f° %.0f%%", temp, hum);
        } else {
            snprintf(buf, sizeof(buf), "%.0f°C", temp);
        }
        lv_label_set_text(env_text_label_, buf);
        lv_obj_remove_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
    }
}
