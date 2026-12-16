// DualShock 4 stick shaping: see pad_shaping.h.
#include "pad_shaping.h"
#include <math.h>

PadStickShape pad_default_stick_shape(void) {
    return (PadStickShape){.inner = 0.12f, .outer = 0.95f, .curve = PAD_CURVE_QUADRATIC, .exponent = 2.0f};
}

PadLookSettings pad_default_look_settings(void) {
    return (PadLookSettings){.speed_x = 1.0f, .speed_y = 0.8f, .invert_y = 0, .counts_per_second = 1500.0f,
                             .turn_accel = 1.0f, .accel_delay_ms = 250, .accel_ramp_ms = 400};
}

float pad_axis_from_u8(uint8_t value) {
    // 128 is the centre; the two halves are scaled separately so both ends reach +-1.
    return value >= 128 ? (float)(value - 128) / 127.0f : (float)(value - 128) / 128.0f;
}

int16_t pad_axis_to_sdl(float value) {
    if (!(value > -1.0f)) return -32768;   // also NaN
    if (value >= 1.0f) return 32767;
    return (int16_t)lrintf(value * (value < 0 ? 32768.0f : 32767.0f));
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

float pad_apply_curve(const PadStickShape *shape, float m) {
    m = clamp01(m);
    switch (shape->curve) {
    case PAD_CURVE_LINEAR: return m;
    case PAD_CURVE_QUADRATIC: return m * m;
    case PAD_CURVE_CUBIC: return m * m * m;
    case PAD_CURVE_EXPONENT: return shape->exponent > 0 ? powf(m, shape->exponent) : m;
    }
    return m;
}

void pad_shape_stick(const PadStickShape *shape, float x, float y, float *out_x, float *out_y) {
    float magnitude = sqrtf(x * x + y * y);
    float inner = clamp01(shape->inner), outer = clamp01(shape->outer);
    if (outer <= inner) outer = inner + 0.01f;
    if (!(magnitude > inner)) { *out_x = *out_y = 0; return; }
    float scaled = pad_apply_curve(shape, (magnitude - inner) / (outer - inner));
    *out_x = x / magnitude * scaled;
    *out_y = y / magnitude * scaled;
}

float pad_turn_multiplier(const PadLookSettings *settings, PadLookState *state, float magnitude, uint32_t dt_ms) {
    if (magnitude < 0.98f || settings->turn_accel <= 0) { state->held_ms = 0; return 1.0f; }
    if (state->held_ms < UINT32_MAX - dt_ms) state->held_ms += dt_ms;
    if (state->held_ms <= settings->accel_delay_ms) return 1.0f;
    uint32_t ramping = state->held_ms - settings->accel_delay_ms;
    float progress = settings->accel_ramp_ms ? clamp01((float)ramping / (float)settings->accel_ramp_ms) : 1.0f;
    return 1.0f + settings->turn_accel * progress;
}

void pad_look_delta(const PadLookSettings *settings, PadLookState *state, float sx, float sy, uint32_t dt_ms,
                    int *dx, int *dy) {
    float magnitude = sqrtf(sx * sx + sy * sy);
    float multiplier = pad_turn_multiplier(settings, state, magnitude, dt_ms);
    float seconds = (float)dt_ms / 1000.0f;
    float base = settings->counts_per_second * seconds * multiplier;
    float fx = state->carry_x + sx * settings->speed_x * base;
    float fy = state->carry_y + sy * settings->speed_y * base * (settings->invert_y ? -1.0f : 1.0f);
    *dx = (int)truncf(fx);
    *dy = (int)truncf(fy);
    state->carry_x = fx - (float)*dx;
    state->carry_y = fy - (float)*dy;
    if (sx == 0) state->carry_x = 0;   // no drift once the stick is released
    if (sy == 0) state->carry_y = 0;
}
