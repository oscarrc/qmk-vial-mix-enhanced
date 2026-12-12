// SPDX-License-Identifier: GPL-2.0-or-later
#include "mix_engine.h"
#include <stdlib.h>
#include <string.h>
#define V(n) c->value[MIX_##n]
static uint16_t u16(const uint8_t *p) {
    return p[0] | (uint16_t)p[1] << 8;
}
static uint32_t u32(const uint8_t *p) {
    return u16(p) | (uint32_t)u16(p + 2) << 16;
}
static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++)
        p[i] = v >> (8 * i);
}
void mix_defaults(mix_config_t *c, bool enhanced) {
    memcpy(c->value, enhanced ? mix_enhanced : mix_default_values, sizeof(c->value));
}
static void rect(unsigned zone, unsigned size, int *x0, int *y0, int *x1, int *y1) {
    int w = size * 1024 / 100;
    *x0   = (zone == 1 || zone == 3 || zone == 5) ? 1024 - w : 0;
    *x1   = (zone == 1 || zone == 3 || zone == 5) ? 1024 : w;
    *y0   = (zone == 2 || zone == 3) ? 1024 - w : 0;
    *y1   = zone >= 4 ? 1024 : ((zone == 2 || zone == 3) ? 1024 : w);
}
bool mix_validate(const mix_config_t *c) {
    for (unsigned i = 0; i < MIX_FIELD_COUNT; i++)
        if (c->value[i] < mix_minimum[i] || c->value[i] > mix_maximum[i]) return false;
    if (V(RIGHT) && V(MIDDLE)) {
        int a, b, d, e, f, g, h, j;
        rect(V(RIGHT_ZONE), V(RIGHT_SIZE), &a, &b, &d, &e);
        rect(V(MIDDLE_ZONE), V(MIDDLE_SIZE), &f, &g, &h, &j);
        if (a < h && f < d && b < j && g < e) return false;
    }
    return true;
}
void mix_encode(const mix_config_t *c, uint8_t *p) {
    for (unsigned i = 0; i < MIX_FIELD_COUNT; i++) {
        p[2 * i]     = c->value[i];
        p[2 * i + 1] = c->value[i] >> 8;
    }
}
bool mix_decode(mix_config_t *c, const uint8_t *p) {
    mix_config_t tmp;
    for (unsigned i = 0; i < MIX_FIELD_COUNT; i++)
        tmp.value[i] = u16(p + 2 * i);
    if (!mix_validate(&tmp)) return false;
    *c = tmp;
    return true;
}
uint32_t mix_crc(const uint8_t *p, unsigned n) {
    uint32_t crc = ~0u;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
int mix_revision_compare(uint32_t a, uint8_t aw, uint32_t b, uint8_t bw) {
    if (a != b) return (int32_t)(a - b) > 0 ? 1 : -1;
    return aw == bw ? 0 : (aw > bw ? 1 : -1);
}
void mix_record_encode(const mix_config_t *c, uint32_t revision, uint8_t writer, uint8_t *p) {
    memset(p, 0, MIX_RECORD_SIZE);
    memcpy(p, "MIXT", 4);
    p[4] = MIX_SCHEMA;
    p[5] = MIX_CONFIG_SIZE;
    p[6] = writer;
    put32(p + 8, revision);
    mix_encode(c, p + 12);
    put32(p + 12 + MIX_CONFIG_SIZE, mix_crc(p, 12 + MIX_CONFIG_SIZE));
}
bool mix_record_decode(mix_config_t *c, uint32_t *revision, uint8_t *writer, const uint8_t *p) {
    // Schema 1 is the first released format. Unknown versions are never guessed.
    if (memcmp(p, "MIXT", 4) || p[4] != MIX_SCHEMA || p[5] != MIX_CONFIG_SIZE || p[6] > 1 || p[7] || u32(p + 12 + MIX_CONFIG_SIZE) != mix_crc(p, 12 + MIX_CONFIG_SIZE)) return false;
    if (!mix_decode(c, p + 12)) return false;
    *revision = u32(p + 8);
    *writer   = p[6];
    return true;
}
static bool in_zone(unsigned zone, unsigned size, int x, int y) {
    int a, b, d, e;
    rect(zone, size, &a, &b, &d, &e);
    return x >= a && x < d && y >= b && y < e;
}
uint8_t mix_zone(const mix_config_t *c, int x, int y) {
    if (V(RIGHT) && in_zone(V(RIGHT_ZONE), V(RIGHT_SIZE), x, y)) return 2;
    if (V(MIDDLE) && in_zone(V(MIDDLE_ZONE), V(MIDDLE_SIZE), x, y)) return 4;
    return V(LEFT) ? 1 : 0;
}
void mix_engine_reset(mix_engine_t *s) {
    memset(s, 0, sizeof(*s));
}
void mix_engine_type(mix_engine_t *s, uint32_t now) {
    s->typing_at = now;
    s->typed     = true;
}
static int32_t divide(int32_t value, int32_t *remainder, int divisor) {
    value += *remainder;
    int32_t out = value / divisor;
    *remainder  = value - out * divisor;
    return out;
}
static int clamp(int x, int lo, int hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}
static void clear_motion(mix_engine_t *s) {
    s->rx = s->ry = s->rv = s->rh = s->smooth_x = s->smooth_y = 0;
}
mix_output_t mix_engine_step(mix_engine_t *s, const mix_config_t *c, mix_sample_t p, uint32_t now, bool keyboard_button) {
    mix_output_t o = {0};
    // Pulse lasts one report. A held drag is a separate state.
    bool pulse    = s->pulse != 0;
    s->pulse      = 0;
    bool suppress = V(TYPING) && s->typed && (uint32_t)(now - s->typing_at) < V(TYPING_DELAY) && !s->dragging && !keyboard_button;
    if (!V(ENABLED) || suppress) {
        s->touch = s->dragging = s->have_tap = false;
        s->blocked                           = true;
        clear_motion(s);
        return o;
    }
    if (!p.valid) {
        o.buttons = s->dragging ? s->tap_button : 0;
        return o;
    }
    s->sample_at = now;
    if (p.z < V(PRESSURE)) p.touch = false;
    int x = clamp(p.x, 0, 1023), y = clamp(p.y, 0, 1023), t;
    switch (V(ROTATION)) {
        case 1:
            t = x;
            x = y;
            y = 1023 - t;
            break;
        case 2:
            x = 1023 - x;
            y = 1023 - y;
            break;
        case 3:
            t = x;
            x = 1023 - y;
            y = t;
            break;
    }
    if (V(INVERT_X)) x = 1023 - x;
    if (V(INVERT_Y)) y = 1023 - y;
    // Require lift after suppression/config changes. Never interpret a held finger as a new tap.
    if (s->blocked) {
        if (!p.touch) s->blocked = false;
        return o;
    }
    if (p.touch && !s->touch) {
        s->touch   = true;
        s->down_at = now;
        s->down_x = s->x = x;
        s->down_y = s->y = y;
        s->cancelled = s->scrolling = false;
        s->tap_button               = mix_zone(c, x, y);
        clear_motion(s);
        s->dragging = V(TAP) && V(DRAG) && s->have_tap && (uint32_t)(now - s->last_tap) <= V(DOUBLE_MS) && s->tap_button == s->last_button;
        s->have_tap = false;
        o.buttons   = s->dragging ? s->tap_button : 0;
        return o;
    }
    if (!p.touch) {
        if (s->touch && !s->dragging && !s->cancelled && !s->scrolling && V(TAP) && s->tap_button && (uint32_t)(now - s->down_at) <= V(TAP_MS) && !pulse) {
            o.buttons = s->pulse = s->tap_button;
            s->last_tap          = now;
            s->last_button       = s->tap_button;
            s->have_tap          = true;
        }
        s->touch = s->dragging = false;
        clear_motion(s);
        return o;
    }
    if (!s->touch) return o;
    int dx = x - s->x, dy = y - s->y;
    if (abs(x - s->down_x) > V(TAP_MOVE) || abs(y - s->down_y) > V(TAP_MOVE)) s->cancelled = true;
    if ((uint32_t)(now - s->down_at) > V(TAP_MS)) s->cancelled = true;
    if (abs(dx) + abs(dy) <= V(DEADZONE) && !s->scrolling && !s->scroll_hold && !s->smooth_x && !s->smooth_y) {
        o.buttons = s->dragging ? s->tap_button : 0;
        return o;
    }
    int  cx = s->down_x - 512, cy = s->down_y - 512;
    bool zone = false;
    if (V(SCROLL) && V(SCROLL_MODE)) {
        switch (V(SCROLL_MODE)) {
            case 1: {
                int radius = 512 * (100 - V(SCROLL_WIDTH)) / 100;
                zone       = cx * cx + cy * cy >= radius * radius;
                break;
            }
            case 2:
                zone = s->down_x < V(SCROLL_WIDTH) * 1024 / 100;
                break;
            case 3:
                zone = s->down_x >= 1024 - V(SCROLL_WIDTH) * 1024 / 100;
                break;
        }
    }
    if (V(SCROLL) && !s->dragging && (s->scroll_hold || zone) && !s->scrolling) {
        // Zone taps tolerate the same contact jitter as ordinary taps. Hold mode is explicit intent.
        unsigned threshold = !s->scroll_hold && V(TAP) ? V(TAP_MOVE) : V(DEADZONE);
        if (abs(x - s->down_x) <= threshold && abs(y - s->down_y) <= threshold) return o;
        s->scrolling = true;
    }
    if (s->scrolling) {
        s->cancelled = true;
        int vertical = dy;
        if (!s->scroll_hold && V(SCROLL_MODE) == 1) {
            int px = s->x - 512, py = s->y - 512, r2 = px * px + py * py;
            vertical = r2 > 4096 ? (px * dy - py * dx) * 512 / r2 : 0;
        }
        int gain      = 100 + V(SCROLL_ACCEL) * clamp(abs(dx) + abs(dy), 0, 100);
        int direction = V(NATURAL) ? -1 : 1;
        int v         = divide(-vertical * (int)V(SCROLL_SPEED) * gain * direction / 100, &s->rv, 3200);
        int h         = s->scroll_hold && V(HORIZONTAL) ? divide(dx * (int)V(SCROLL_SPEED) * gain * direction / 100, &s->rh, 3200) : 0;
        o.v           = clamp(v, -127, 127);
        o.h           = clamp(h, -127, 127);
    } else {
        int     gain   = 100 + V(ACCELERATION) * clamp(abs(dx) + abs(dy), 0, 100);
        int     factor = s->precision ? V(PRECISION) : 100;
        int32_t vx = dx * 256, vy = dy * 256;
        if (V(SMOOTHING)) {
            int divisor = V(SMOOTHING) + 1;
            s->smooth_x += (vx - s->smooth_x) / divisor;
            s->smooth_y += (vy - s->smooth_y) / divisor;
            vx = s->smooth_x;
            vy = s->smooth_y;
        }
        // Bound intermediate products: normalize gain before multiplying by speed.
        vx  = vx * gain / 100;
        vy  = vy * gain / 100;
        vx  = vx * V(SPEED) / 100;
        vy  = vy * V(SPEED) / 100;
        vx  = vx * factor / 100;
        vy  = vy * factor / 100;
        o.x = clamp(divide(vx, &s->rx, 256), -32767, 32767);
        o.y = clamp(divide(vy, &s->ry, 256), -32767, 32767);
    }
    s->x      = x;
    s->y      = y;
    o.buttons = s->dragging ? s->tap_button : 0;
    return o;
}
