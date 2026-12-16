// DualShock 4 stick shaping (fork PS4, research.md R5, task T038): radial dead
// zone with rescaling, response curve, turn acceleration, and stick-to-mouse
// camera movement with sub-count carry. Pure C, no console API: tested on the
// host by tests/checks_ps4_pad_shaping.c. Defaults come from data-model.md
// (SettingsProfile) and contracts/settings.md.
#ifndef RT_PS4_PAD_SHAPING_H
#define RT_PS4_PAD_SHAPING_H
#include <stdint.h>

typedef enum { PAD_CURVE_LINEAR, PAD_CURVE_QUADRATIC, PAD_CURVE_CUBIC, PAD_CURVE_EXPONENT } PadCurve;

typedef struct {
    float inner;      // stick_deadzone_inner: magnitude below which the stick reads 0 (0.12)
    float outer;      // stick_deadzone_outer: magnitude from which it reads 1 (0.95)
    PadCurve curve;   // stick_curve (quadratic)
    float exponent;   // PAD_CURVE_EXPONENT only (> 0)
} PadStickShape;

typedef struct {
    float speed_x, speed_y;   // look_speed_x / look_speed_y (1.0 / 0.8)
    int invert_y;             // invert_y
    float counts_per_second;  // mouse counts per second at speed 1, full deflection
    float turn_accel;         // extra speed reached at full deflection (1.0: up to x2)
    uint32_t accel_delay_ms;  // turn_accel_delay_ms: full deflection held this long first (250)
    uint32_t accel_ramp_ms;   // then the extra speed grows linearly over this time
} PadLookSettings;

typedef struct {
    uint32_t held_ms;         // time at full deflection
    float carry_x, carry_y;   // fractions of a mouse count not yet sent
} PadLookState;

PadStickShape pad_default_stick_shape(void);
PadLookSettings pad_default_look_settings(void);

// DS4 axis byte (0..255, 128 centre) to -1..1; 0 and 255 reach exactly -1 and 1.
float pad_axis_from_u8(uint8_t value);
// -1..1 to an SDL controller axis (-32768..32767), clamped.
int16_t pad_axis_to_sdl(float value);
// Radial dead zone + curve: the direction is kept, the magnitude remapped from
// [inner, outer] to [0, 1] (continuous at both ends) then curved.
void pad_shape_stick(const PadStickShape *shape, float x, float y, float *out_x, float *out_y);
// Response curve on a magnitude in [0, 1].
float pad_apply_curve(const PadStickShape *shape, float magnitude);
// Turn acceleration multiplier (>= 1) after dt_ms with the shaped stick at
// `magnitude`; full deflection is magnitude >= 0.98, anything less resets it.
float pad_turn_multiplier(const PadLookSettings *settings, PadLookState *state, float magnitude, uint32_t dt_ms);
// Shaped right stick (sx, sy) over dt_ms to whole mouse counts (dx, dy);
// remainders carry to the next call so slow aiming is not lost.
void pad_look_delta(const PadLookSettings *settings, PadLookState *state, float sx, float sy, uint32_t dt_ms,
                    int *dx, int *dy);

#endif
