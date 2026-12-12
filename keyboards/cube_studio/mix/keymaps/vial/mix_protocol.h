// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "mix_engine.h"
typedef struct {
    uint8_t  bytes[MIX_CONFIG_SIZE], received[MIX_CONFIG_SIZE];
    uint32_t started, revision;
    bool     active;
} mix_protocol_t;
// Return 1 when settings changed, 2 for commit request, otherwise 0.
int mix_protocol(mix_protocol_t *s, mix_config_t *c, uint32_t revision, bool unlocked, uint8_t *packet, unsigned length, uint32_t now);
