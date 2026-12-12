// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "mix_fields.h"
#define MIX_SCHEMA 1
#define MIX_CONFIG_SIZE (MIX_FIELD_COUNT * 2)
#define MIX_RECORD_SIZE (16 + MIX_CONFIG_SIZE)
typedef struct {
    uint16_t value[MIX_FIELD_COUNT];
} mix_config_t;
typedef struct {
    uint16_t x, y;
    uint8_t  z;
    bool     touch, valid;
} mix_sample_t;
typedef struct {
    int16_t x, y;
    int8_t  v, h;
    uint8_t buttons;
} mix_output_t;
typedef struct {
    uint32_t down_at, last_tap, typing_at, sample_at;
    bool     touch, cancelled, scrolling, dragging, typed, blocked, have_tap, precision, scroll_hold;
    uint8_t  tap_button, last_button, pulse;
    int16_t  x, y, down_x, down_y;
    int32_t  rx, ry, rv, rh, smooth_x, smooth_y;
} mix_engine_t;
void         mix_defaults(mix_config_t *c, bool enhanced);
bool         mix_validate(const mix_config_t *c);
void         mix_encode(const mix_config_t *c, uint8_t *bytes);
bool         mix_decode(mix_config_t *c, const uint8_t *bytes);
uint32_t     mix_crc(const uint8_t *p, unsigned n);
int          mix_revision_compare(uint32_t a, uint8_t aw, uint32_t b, uint8_t bw);
void         mix_record_encode(const mix_config_t *c, uint32_t revision, uint8_t writer, uint8_t *p);
bool         mix_record_decode(mix_config_t *c, uint32_t *revision, uint8_t *writer, const uint8_t *p);
uint8_t      mix_zone(const mix_config_t *c, int x, int y);
void         mix_engine_reset(mix_engine_t *s);
void         mix_engine_type(mix_engine_t *s, uint32_t now);
mix_output_t mix_engine_step(mix_engine_t *s, const mix_config_t *c, mix_sample_t sample, uint32_t now, bool keyboard_button);
