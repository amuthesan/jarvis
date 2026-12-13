#ifndef JARVIS_LCD_DISPLAY_H
#define JARVIS_LCD_DISPLAY_H

#include "display/lcd_display.h"
#include <lvgl.h>
#include <string>

class JarvisLcdDisplay : public SpiLcdDisplay {
public:
    enum JarvisState {
        kStateStandby,
        kStateListening,
        kStateThinking,
        kStateSpeaking,
        kStateAction
    };

    JarvisLcdDisplay(esp_lcd_panel_io_handle_t io_handle,
                     esp_lcd_panel_handle_t panel_handle,
                     int width,
                     int height,
                     int offset_x,
                     int offset_y,
                     bool mirror_x,
                     bool mirror_y,
                     bool swap_xy);
    virtual ~JarvisLcdDisplay();

    virtual void SetupUI() override;
    virtual void SetTheme(Theme* theme) override;
    virtual void SetStatus(const char* status) override;
    virtual void SetEmotion(const char* emotion) override;
    virtual void SetChatMessage(const char* role, const char* content) override;
    virtual void UpdateStatusBar(bool update_all = false) override;
    virtual void ShowMeshtasticMessage(const char* sender, const char* text, bool is_dm, float snr) override;
    virtual void HideMeshtasticMessage() override;

private:
    // Status Bar Environmental Metrics
    lv_obj_t* env_container_ = nullptr;
    lv_obj_t* env_icon_label_ = nullptr;
    lv_obj_t* env_text_label_ = nullptr;

    // Arc Reactor Rings
    lv_obj_t* reactor_container_ = nullptr;
    lv_obj_t* arc_outer_1_ = nullptr;
    lv_obj_t* arc_outer_2_ = nullptr;
    lv_obj_t* arc_outer_3_ = nullptr;
    lv_obj_t* arc_mid_1_ = nullptr;
    lv_obj_t* arc_mid_2_ = nullptr;
    lv_obj_t* arc_inner_ = nullptr;
    lv_obj_t* core_circle_ = nullptr;
    lv_obj_t* core_center_dot_ = nullptr;

    // Meshtastic HUD Overlay Card
    lv_obj_t* meshtastic_container_ = nullptr;
    lv_obj_t* mesh_header_label_ = nullptr;
    lv_obj_t* mesh_snr_label_ = nullptr;
    lv_obj_t* mesh_divider_ = nullptr;
    lv_obj_t* mesh_sender_label_ = nullptr;
    lv_obj_t* mesh_body_label_ = nullptr;
    lv_obj_t* mesh_footer_label_ = nullptr;
    lv_timer_t* mesh_dismiss_timer_ = nullptr;

    // Animation variables
    lv_timer_t* anim_timer_ = nullptr;
    float rot_outer_ = 0.0f;
    float rot_mid_ = 0.0f;
    float pulse_phase_ = 0.0f;
    JarvisState current_state_ = kStateStandby;
    int action_counter_ = 0;

    static void AnimTimerCb(lv_timer_t* timer);
    static void MeshDismissTimerCb(lv_timer_t* timer);
    void UpdateAnimation();
    void SetJarvisState(JarvisState state);
    void UpdateColorsForState();
};

#endif // JARVIS_LCD_DISPLAY_H
