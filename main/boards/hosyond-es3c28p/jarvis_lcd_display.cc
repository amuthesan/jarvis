#include "jarvis_lcd_display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "board.h"
#include <material_symbols.h>
#include <esp_log.h>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <string>
#include <cstdlib>

#define TAG "JarvisLcdDisplay"

// Colors
#define COLOR_BG            lv_color_hex(0x000000) // Pitch black background
#define COLOR_CYAN_PRIMARY  lv_color_hex(0x00f0ff) // Electric glowing cyan
#define COLOR_CYAN_MID      lv_color_hex(0x00b4d8) // Tech blue-cyan
#define COLOR_CYAN_DIM      lv_color_hex(0x005577) // Dim HUD lines
#define COLOR_CORE_GLOW     lv_color_hex(0xd0ffff) // Core white-cyan
#define COLOR_GOLD_ACTION   lv_color_hex(0xffb700) // Stark armor gold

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
}

JarvisLcdDisplay::~JarvisLcdDisplay() {
    if (anim_timer_ != nullptr) {
        lv_timer_delete(anim_timer_);
        anim_timer_ = nullptr;
    }
    if (mesh_dismiss_timer_ != nullptr) {
        lv_timer_delete(mesh_dismiss_timer_);
        mesh_dismiss_timer_ = nullptr;
    }
}

void JarvisLcdDisplay::SetupUI() {
    // 1. Initialize base display components
    SpiLcdDisplay::SetupUI();
    DisplayLockGuard lock(this);

    auto screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    // 2. Ensure container uses pitch dark background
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

    // 4. Style XiaoZhi's native top bar & status bar with high-tech cyan/gold styling
    if (top_bar_ != nullptr) {
        lv_obj_set_style_bg_opa(top_bar_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_top(top_bar_, 4, 0);
        lv_obj_set_style_pad_left(top_bar_, 10, 0);
        lv_obj_set_style_pad_right(top_bar_, 10, 0);
    }
    if (status_bar_ != nullptr) {
        lv_obj_set_style_bg_opa(status_bar_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_top(status_bar_, 4, 0);
    }
    if (status_label_ != nullptr) {
        lv_obj_set_style_text_color(status_label_, COLOR_CYAN_PRIMARY, 0);
    }
    if (notification_label_ != nullptr) {
        lv_obj_set_style_text_color(notification_label_, COLOR_GOLD_ACTION, 0);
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

    // 4b. Dedicated J.A.R.V.I.S Environmental Telemetry HUD Badge
    // Positioned vertically on the left side of the screen to prevent overlap with Arc Reactor
    {
        auto lvgl_theme = static_cast<LvglTheme*>(current_theme_);
        auto text_font = lvgl_theme ? lvgl_theme->text_font()->font() : nullptr;
        auto icon_font = lvgl_theme ? lvgl_theme->icon_font()->font() : nullptr;

        env_container_ = lv_obj_create(screen);
        lv_obj_set_size(env_container_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(env_container_, lv_color_hex(0x02101b), 0);
        lv_obj_set_style_bg_opa(env_container_, LV_OPA_70, 0);
        lv_obj_set_style_border_color(env_container_, lv_color_hex(0x005577), 0);
        lv_obj_set_style_border_width(env_container_, 1, 0);
        lv_obj_set_style_radius(env_container_, 8, 0);
        lv_obj_set_style_pad_left(env_container_, 4, 0);
        lv_obj_set_style_pad_right(env_container_, 4, 0);
        lv_obj_set_style_pad_top(env_container_, 6, 0);
        lv_obj_set_style_pad_bottom(env_container_, 6, 0);
        lv_obj_set_style_pad_row(env_container_, 3, 0);
        lv_obj_set_flex_flow(env_container_, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(env_container_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_align(env_container_, LV_ALIGN_LEFT_MID, 4, -4);
        lv_obj_set_scrollbar_mode(env_container_, LV_SCROLLBAR_MODE_OFF);

        env_icon_label_ = lv_label_create(env_container_);
        lv_label_set_text(env_icon_label_, MATERIAL_SYMBOLS_DEVICE_THERMOSTAT);
        if (icon_font) {
            lv_obj_set_style_text_font(env_icon_label_, icon_font, 0);
        }
        lv_obj_set_style_text_color(env_icon_label_, COLOR_CYAN_PRIMARY, 0);

        env_text_label_ = lv_label_create(env_container_);
        lv_label_set_text(env_text_label_, "--");
        if (text_font) {
            lv_obj_set_style_text_font(env_text_label_, text_font, 0);
        }
        lv_obj_set_style_text_color(env_text_label_, COLOR_CYAN_PRIMARY, 0);
        lv_obj_set_style_text_align(env_text_label_, LV_TEXT_ALIGN_CENTER, 0);

        // Initially hidden until valid sensor data arrives
        lv_obj_add_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
    }

    // 5. Style XiaoZhi's native bottom bar for subtitles / chat text
    if (bottom_bar_ != nullptr) {
        lv_obj_set_style_bg_color(bottom_bar_, lv_color_hex(0x02101b), 0);
        lv_obj_set_style_bg_opa(bottom_bar_, LV_OPA_80, 0);
        lv_obj_set_style_border_color(bottom_bar_, lv_color_hex(0x007799), 0);
        lv_obj_set_style_border_width(bottom_bar_, 1, 0);
        lv_obj_set_style_radius(bottom_bar_, 4, 0);
    }
    if (chat_message_label_ != nullptr) {
        lv_obj_set_style_text_color(chat_message_label_, lv_color_hex(0xffffff), 0);
    }

    // 6. Central Arc Reactor Container (Shifted slightly right to balance left telemetry HUD)
    reactor_container_ = lv_obj_create(screen);
    lv_obj_set_size(reactor_container_, 152, 152);
    lv_obj_set_style_bg_opa(reactor_container_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(reactor_container_, 0, 0);
    lv_obj_set_style_pad_all(reactor_container_, 0, 0);
    lv_obj_align(reactor_container_, LV_ALIGN_CENTER, 14, -4);
    lv_obj_set_scrollbar_mode(reactor_container_, LV_SCROLLBAR_MODE_OFF);

    // Helper to create an arc ring without knob
    auto create_ring = [this](int size, lv_color_t color, int line_width, int start_ang, int end_ang) {
        lv_obj_t* arc = lv_arc_create(reactor_container_);
        lv_obj_set_size(arc, size, size);
        lv_obj_center(arc);
        lv_obj_remove_style(arc, nullptr, LV_PART_KNOB);
        lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
        lv_obj_set_style_arc_width(arc, line_width, LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
        lv_arc_set_angles(arc, start_ang, end_ang);
        return arc;
    };

    // Ring Layer 1: Outer segmented reticle (D=144px)
    arc_outer_1_ = create_ring(144, COLOR_CYAN_PRIMARY, 2, 0, 75);
    arc_outer_2_ = create_ring(144, COLOR_CYAN_PRIMARY, 2, 120, 195);
    arc_outer_3_ = create_ring(144, COLOR_CYAN_PRIMARY, 2, 240, 315);

    // Ring Layer 2: Middle counter-rotating power ring (D=106px)
    arc_mid_1_ = create_ring(106, COLOR_CYAN_MID, 3, 0, 110);
    arc_mid_2_ = create_ring(106, COLOR_CYAN_MID, 3, 180, 290);

    // Ring Layer 3: High energy inner ring (D=70px)
    arc_inner_ = create_ring(70, COLOR_CYAN_PRIMARY, 3, 0, 300);

    // Ring Layer 4: Core Circle Housing (D=40px)
    core_circle_ = lv_obj_create(reactor_container_);
    lv_obj_set_size(core_circle_, 40, 40);
    lv_obj_center(core_circle_);
    lv_obj_set_style_radius(core_circle_, 20, 0);
    lv_obj_set_style_bg_color(core_circle_, lv_color_hex(0x001a2e), 0);
    lv_obj_set_style_bg_opa(core_circle_, LV_OPA_90, 0);
    lv_obj_set_style_border_color(core_circle_, COLOR_CYAN_PRIMARY, 0);
    lv_obj_set_style_border_width(core_circle_, 2, 0);
    lv_obj_set_scrollbar_mode(core_circle_, LV_SCROLLBAR_MODE_OFF);

    // Center glowing energy dot (D=16px)
    core_center_dot_ = lv_obj_create(reactor_container_);
    lv_obj_set_size(core_center_dot_, 16, 16);
    lv_obj_center(core_center_dot_);
    lv_obj_set_style_radius(core_center_dot_, 8, 0);
    lv_obj_set_style_bg_color(core_center_dot_, COLOR_CORE_GLOW, 0);
    lv_obj_set_style_border_width(core_center_dot_, 0, 0);

    // 6b. Meshtastic HUD Overlay Card (Modern, Centered, Zero Overlap with Top Status Bar)
    // Screen is 320x240. Top bar occupies y = 0..30. Card sits cleanly at y = 38..194, leaving top & bottom bars clear.
    meshtastic_container_ = lv_obj_create(screen);
    lv_obj_set_size(meshtastic_container_, 294, 156);
    lv_obj_align(meshtastic_container_, LV_ALIGN_TOP_MID, 0, 38);
    lv_obj_set_style_bg_color(meshtastic_container_, lv_color_hex(0x051321), 0);
    lv_obj_set_style_bg_opa(meshtastic_container_, LV_OPA_90, 0);
    lv_obj_set_style_border_color(meshtastic_container_, COLOR_CYAN_PRIMARY, 0);
    lv_obj_set_style_border_width(meshtastic_container_, 2, 0);
    lv_obj_set_style_radius(meshtastic_container_, 10, 0);
    lv_obj_set_style_pad_all(meshtastic_container_, 8, 0);
    lv_obj_set_scrollbar_mode(meshtastic_container_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(meshtastic_container_, LV_OBJ_FLAG_HIDDEN); // Hidden by default
    lv_obj_add_flag(meshtastic_container_, LV_OBJ_FLAG_CLICKABLE); // Tap anywhere to dismiss
    lv_obj_add_event_cb(meshtastic_container_, [](lv_event_t* e) {
        auto* self = static_cast<JarvisLcdDisplay*>(lv_event_get_user_data(e));
        if (self != nullptr) {
            self->HideMeshtasticMessage();
        }
    }, LV_EVENT_CLICKED, this);

    // Header: [ DIRECT MESSAGE ] or [ MESH CHANNEL ] (Full width, zero overlap)
    mesh_header_label_ = lv_label_create(meshtastic_container_);
    lv_obj_align(mesh_header_label_, LV_ALIGN_TOP_LEFT, 4, 2);
    lv_obj_set_style_text_color(mesh_header_label_, COLOR_CYAN_PRIMARY, 0);
    lv_label_set_text(mesh_header_label_, "[ MESH CHANNEL ]");

    mesh_snr_label_ = nullptr;

    // Modern cyber divider line
    mesh_divider_ = lv_obj_create(meshtastic_container_);
    lv_obj_set_size(mesh_divider_, 274, 1);
    lv_obj_align(mesh_divider_, LV_ALIGN_TOP_MID, 0, 20);
    lv_obj_set_style_bg_color(mesh_divider_, lv_color_hex(0x0e3b57), 0);
    lv_obj_set_style_border_width(mesh_divider_, 0, 0);
    lv_obj_set_style_pad_all(mesh_divider_, 0, 0);

    // Sender label: FROM: PiKa_3368
    mesh_sender_label_ = lv_label_create(meshtastic_container_);
    lv_obj_align(mesh_sender_label_, LV_ALIGN_TOP_LEFT, 2, 26);
    lv_obj_set_style_text_color(mesh_sender_label_, COLOR_GOLD_ACTION, 0);
    lv_label_set_text(mesh_sender_label_, "FROM: --");

    // Message Body label: wrap multiline, centered/readable
    mesh_body_label_ = lv_label_create(meshtastic_container_);
    lv_obj_align(mesh_body_label_, LV_ALIGN_TOP_LEFT, 2, 46);
    lv_obj_set_width(mesh_body_label_, 272);
    lv_label_set_long_mode(mesh_body_label_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(mesh_body_label_, lv_color_hex(0xffffff), 0);
    lv_label_set_text(mesh_body_label_, "");

    // Footer label: centered dismiss prompt
    mesh_footer_label_ = lv_label_create(meshtastic_container_);
    lv_obj_align(mesh_footer_label_, LV_ALIGN_BOTTOM_MID, 0, -1);
    lv_obj_set_style_text_color(mesh_footer_label_, COLOR_CYAN_DIM, 0);
    lv_label_set_text(mesh_footer_label_, "-- LORA MESH • TAP TO DISMISS --");

    // 7. Start smooth 30ms (33 fps) animation timer
    anim_timer_ = lv_timer_create(AnimTimerCb, 30, this);
    ESP_LOGI(TAG, "Iron Man J.A.R.V.I.S. Arc Reactor HUD initialized successfully");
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
        if (env_text_label_ != nullptr && lvgl_theme->text_font() != nullptr) {
            lv_obj_set_style_text_font(env_text_label_, lvgl_theme->text_font()->font(), 0);
            lv_obj_set_style_text_color(env_text_label_, COLOR_CYAN_PRIMARY, 0);
        }
        if (mesh_body_label_ != nullptr && lvgl_theme->text_font() != nullptr) {
            lv_obj_set_style_text_font(mesh_body_label_, lvgl_theme->text_font()->font(), 0);
        }
    }
}

void JarvisLcdDisplay::AnimTimerCb(lv_timer_t* timer) {
    auto self = static_cast<JarvisLcdDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->UpdateAnimation();
    }
}

void JarvisLcdDisplay::UpdateAnimation() {
    float rot_speed_outer = 0.8f;
    float rot_speed_mid = -1.2f;
    float pulse_speed = 0.05f;

    switch (current_state_) {
        case kStateListening:
            rot_speed_outer = 3.2f;
            rot_speed_mid = -3.8f;
            pulse_speed = 0.16f;
            break;
        case kStateThinking:
            rot_speed_outer = 5.0f;
            rot_speed_mid = -6.0f;
            pulse_speed = 0.22f;
            break;
        case kStateSpeaking:
            rot_speed_outer = 1.6f;
            rot_speed_mid = -2.0f;
            pulse_speed = 0.14f;
            break;
        case kStateAction:
            rot_speed_outer = 4.0f;
            rot_speed_mid = -4.5f;
            pulse_speed = 0.25f;
            break;
        case kStateStandby:
        default:
            rot_speed_outer = 0.8f;
            rot_speed_mid = -1.2f;
            pulse_speed = 0.05f;
            break;
    }

    rot_outer_ += rot_speed_outer;
    if (rot_outer_ >= 360.0f) rot_outer_ -= 360.0f;
    if (rot_outer_ < 0.0f) rot_outer_ += 360.0f;

    rot_mid_ += rot_speed_mid;
    if (rot_mid_ >= 360.0f) rot_mid_ -= 360.0f;
    if (rot_mid_ < 0.0f) rot_mid_ += 360.0f;

    pulse_phase_ += pulse_speed;
    if (pulse_phase_ >= 6.28318f) pulse_phase_ -= 6.28318f;

    int r_out = static_cast<int>(rot_outer_);
    int r_mid = static_cast<int>(rot_mid_);

    if (arc_outer_1_) lv_arc_set_rotation(arc_outer_1_, r_out);
    if (arc_outer_2_) lv_arc_set_rotation(arc_outer_2_, (r_out + 120) % 360);
    if (arc_outer_3_) lv_arc_set_rotation(arc_outer_3_, (r_out + 240) % 360);

    if (arc_mid_1_) lv_arc_set_rotation(arc_mid_1_, r_mid);
    if (arc_mid_2_) lv_arc_set_rotation(arc_mid_2_, (r_mid + 180) % 360);

    if (arc_inner_) {
        int inner_rot = (360 - r_out * 2) % 360;
        if (inner_rot < 0) inner_rot += 360;
        lv_arc_set_rotation(arc_inner_, inner_rot);
    }

    if (core_center_dot_) {
        float sine_val = (std::sin(pulse_phase_) + 1.0f) * 0.5f;
        lv_opa_t dot_opa = static_cast<lv_opa_t>(130 + sine_val * 125);
        lv_obj_set_style_bg_opa(core_center_dot_, dot_opa, 0);
    }

    if (current_state_ == kStateAction) {
        if (action_counter_ > 0) {
            action_counter_--;
            if (action_counter_ == 0) {
                SetJarvisState(kStateStandby);
            }
        }
    }
}

void JarvisLcdDisplay::SetJarvisState(JarvisState state) {
    if (current_state_ == state && state != kStateAction) return;
    current_state_ = state;
    UpdateColorsForState();
}

void JarvisLcdDisplay::UpdateColorsForState() {
    lv_color_t theme_color = COLOR_CYAN_PRIMARY;

    switch (current_state_) {
        case kStateListening:
            theme_color = lv_color_hex(0x40ffff);
            break;
        case kStateThinking:
            theme_color = lv_color_hex(0x00d4ff);
            break;
        case kStateSpeaking:
            theme_color = lv_color_hex(0x00f0ff);
            break;
        case kStateAction:
            theme_color = COLOR_GOLD_ACTION;
            break;
        case kStateStandby:
        default:
            theme_color = COLOR_CYAN_PRIMARY;
            break;
    }

    if (arc_outer_1_) lv_obj_set_style_arc_color(arc_outer_1_, theme_color, LV_PART_INDICATOR);
    if (arc_outer_2_) lv_obj_set_style_arc_color(arc_outer_2_, theme_color, LV_PART_INDICATOR);
    if (arc_outer_3_) lv_obj_set_style_arc_color(arc_outer_3_, theme_color, LV_PART_INDICATOR);
    if (core_circle_) lv_obj_set_style_border_color(core_circle_, theme_color, 0);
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
    // Suppress cartoon emojis - route emotion to high-tech HUD energy state
    DisplayLockGuard lock(this);
    if (emotion == nullptr) return;

    if (strcmp(emotion, "thinking") == 0) {
        SetJarvisState(kStateThinking);
    } else if (strcmp(emotion, "happy") == 0 || strcmp(emotion, "excited") == 0) {
        SetJarvisState(kStateSpeaking);
    }
}

void JarvisLcdDisplay::SetChatMessage(const char* role, const char* content) {
    // Use XiaoZhi's native bottom bar chat messaging
    SpiLcdDisplay::SetChatMessage(role, content);
    DisplayLockGuard lock(this);

    if (content == nullptr || strlen(content) == 0) return;

    // Check for ARKBOT Robot action trigger
    if (strstr(content, "ARKBOT:") != nullptr) {
        SetJarvisState(kStateAction);
        action_counter_ = 100; // ~3 seconds highlight at 30ms
        // Display on XiaoZhi's native notification label in gold without any layout conflict
        ShowNotification(content, 3000);
    } else if (strcmp(role, "assistant") == 0) {
        SetJarvisState(kStateSpeaking);
    } else if (strcmp(role, "user") == 0) {
        SetJarvisState(kStateListening);

        // Check for temperature calibration intent in user speech or chat command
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
                if ((*p >= '0' && *p <= '9') || (*p == '-' && *(p+1) >= '0' && *(p+1) <= '9')) {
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
            snprintf(buf, sizeof(buf), "%.1f°C\n%.0f%%", temp, hum);
        } else {
            snprintf(buf, sizeof(buf), "%.1f°C", temp);
        }
        lv_label_set_text(env_text_label_, buf);
        // Only unhide telemetry badge if Meshtastic card is NOT currently visible
        if (meshtastic_container_ == nullptr || lv_obj_has_flag(meshtastic_container_, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_add_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
    }
}

void JarvisLcdDisplay::ShowMeshtasticMessage(const char* sender, const char* text, bool is_dm, float snr) {
    DisplayLockGuard lock(this);
    if (meshtastic_container_ == nullptr) {
        return;
    }

    // 1. Hide Arc Reactor while message is displayed, as requested!
    if (reactor_container_ != nullptr) {
        lv_obj_add_flag(reactor_container_, LV_OBJ_FLAG_HIDDEN);
    }

    // 2. Also hide environmental telemetry HUD so the message card has a clean, centered view
    if (env_container_ != nullptr) {
        lv_obj_add_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
    }

    // 3. Header badge: [ DIRECT MESSAGE ] or [ MESH CHANNEL ]
    if (mesh_header_label_ != nullptr) {
        lv_label_set_text(mesh_header_label_, is_dm ? "[ DIRECT MESSAGE ]" : "[ MESH CHANNEL ]");
        lv_obj_set_style_text_color(mesh_header_label_, is_dm ? COLOR_GOLD_ACTION : COLOR_CYAN_PRIMARY, 0);
    }

    // 4. Sender label
    if (mesh_sender_label_ != nullptr) {
        char sender_buf[64];
        snprintf(sender_buf, sizeof(sender_buf), "FROM: %s", (sender && strlen(sender) > 0) ? sender : "Unknown");
        lv_label_set_text(mesh_sender_label_, sender_buf);
    }

    // 5. Message body text
    if (mesh_body_label_ != nullptr) {
        lv_label_set_text(mesh_body_label_, text ? text : "");
    }

    // 6. Footer: Clean SNR and Tap-to-close (Zero overlap with header)
    if (mesh_footer_label_ != nullptr) {
        char footer_buf[80];
        if (snr != 0.0f) {
            snprintf(footer_buf, sizeof(footer_buf), "-- LORA MESH • SNR %+.1fdB • TAP TO CLOSE --", snr);
        } else {
            snprintf(footer_buf, sizeof(footer_buf), "-- LORA MESH • TAP TO CLOSE --");
        }
        lv_label_set_text(mesh_footer_label_, footer_buf);
    }

    // 7. Card border styling: Gold for DM, Cyan for Primary
    lv_obj_set_style_border_color(meshtastic_container_, is_dm ? COLOR_GOLD_ACTION : COLOR_CYAN_PRIMARY, 0);

    // 8. Unhide meshtastic card
    lv_obj_remove_flag(meshtastic_container_, LV_OBJ_FLAG_HIDDEN);

    // 9. Auto-dismiss timer: 20 seconds
    if (mesh_dismiss_timer_ != nullptr) {
        lv_timer_reset(mesh_dismiss_timer_);
    } else {
        mesh_dismiss_timer_ = lv_timer_create(MeshDismissTimerCb, 20000, this);
        lv_timer_set_repeat_count(mesh_dismiss_timer_, 1);
    }
}

void JarvisLcdDisplay::HideMeshtasticMessage() {
    DisplayLockGuard lock(this);
    if (meshtastic_container_ != nullptr) {
        lv_obj_add_flag(meshtastic_container_, LV_OBJ_FLAG_HIDDEN);
    }
    // Restore Arc Reactor!
    if (reactor_container_ != nullptr) {
        lv_obj_remove_flag(reactor_container_, LV_OBJ_FLAG_HIDDEN);
    }
    // Restore Environmental HUD badge if valid data exists
    if (env_container_ != nullptr && env_text_label_ != nullptr) {
        const char* txt = lv_label_get_text(env_text_label_);
        if (txt != nullptr && strcmp(txt, "--") != 0 && strlen(txt) > 0) {
            lv_obj_remove_flag(env_container_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (mesh_dismiss_timer_ != nullptr) {
        lv_timer_delete(mesh_dismiss_timer_);
        mesh_dismiss_timer_ = nullptr;
    }
}

void JarvisLcdDisplay::MeshDismissTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<JarvisLcdDisplay*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->mesh_dismiss_timer_ = nullptr;
        self->HideMeshtasticMessage();
    }
}
