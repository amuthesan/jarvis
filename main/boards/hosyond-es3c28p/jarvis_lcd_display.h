#ifndef JARVIS_LCD_DISPLAY_H
#define JARVIS_LCD_DISPLAY_H

#include "display/lcd_display.h"
#include <lvgl.h>
#include <cstdint>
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

    enum class VisualStyle : uint8_t {
        kHalo = 0,    // "halo"   - Luminous orbital plasma halo (AI Visual Sample inspired)
        kVortex = 1,  // "vortex" - 3D tilted swirling plasma vortex ribbons
        kWave = 2,    // "wave"   - Multi-ribbon glowing harmonic sonic waveform
        kOrb = 3      // "orb"    - Radiant A LAB pulse core with concentric energy ripples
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
    virtual void SetVisualStyle(const std::string& style) override;
    virtual std::string GetVisualStyle() const override;

private:
    static constexpr int kCanvasSize = 180;
    static constexpr int kParticleCount = 28;

    struct Particle {
        float angle;
        float speed;
        float radius_offset;
        float phase;
        uint8_t size;
        uint8_t brightness;
    };

    // Status Bar Environmental Metrics
    lv_obj_t* env_container_ = nullptr;
    lv_obj_t* env_icon_label_ = nullptr;
    lv_obj_t* env_text_label_ = nullptr;

    // Procedural AI Visual Canvas (RGB565 buffer in PSRAM)
    lv_obj_t* visual_canvas_ = nullptr;
    uint16_t* canvas_buf_ = nullptr;
    uint8_t* dist2_lut_ = nullptr;  // Fixed-point distance * 2 from center (0..226)
    uint8_t* angle_lut_ = nullptr;  // Polar angle (0..255)
    int16_t sin_lut_[256] = {};     // Fixed-point sin(i * 2pi / 256) * 256
    uint8_t glow_core_lut_[64] = {};
    uint8_t glow_wide_lut_[64] = {};
    Particle particles_[kParticleCount] = {};

    // Animation state
    lv_timer_t* anim_timer_ = nullptr;
    float time_sec_ = 0.0f;
    float crest_angle_ = 192.0f;  // Starts near top (192/256 = 270 deg)
    float energy_ = 0.15f;        // Smoothed activity level (0..1)
    float target_energy_ = 0.15f;
    float tilt_blend_ = 0.0f;     // Smoothly blends into 3D vortex tilt during Thinking
    JarvisState current_state_ = kStateStandby;
    VisualStyle visual_style_ = VisualStyle::kHalo;
    int action_counter_ = 0;

    static void AnimTimerCb(lv_timer_t* timer);
    void InitVisualTables();
    void UpdateAnimation();
    void RenderHaloFrame();
    void RenderVortexFrame();
    void RenderWaveFrame();
    void RenderOrbFrame();
    void DrawAdditiveGlowDot(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b);
    void DrawAdditivePixel(int x, int y, uint8_t r, uint8_t g, uint8_t b);
    void SetJarvisState(JarvisState state);

    static VisualStyle ParseVisualStyle(const std::string& name);
    static std::string VisualStyleToString(VisualStyle style);
};

#endif // JARVIS_LCD_DISPLAY_H
