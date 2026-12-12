// SPDX-License-Identifier: GPL-2.0-or-later
#include "mix_protocol.h"
#include <string.h>
int mix_protocol(mix_protocol_t *s, mix_config_t *c, uint32_t revision, bool unlocked, uint8_t *p, unsigned length, uint32_t now) {
    if (length != 32) return 0;
    if (p[0] != 0x7d || p[1] != 'M' || p[2] != 'X') {
        p[0] = 0xff;
        return 0;
    }
    uint8_t version = p[3], cmd = p[4], offset = p[6], n = p[7];
    p[5] = 0;
    if (version != 1) {
        p[5] = 1;
        return 0;
    }
    if (s->active && (uint32_t)(now - s->started) > 2000) s->active = false;
    if (cmd >= 2 && cmd <= 5 && !unlocked) {
        p[5]      = 2;
        s->active = false;
        return 0;
    }
    if (cmd == 0) {
        memset(p + 8, 0, 24);
        p[8]  = MIX_SCHEMA;
        p[9]  = MIX_CONFIG_SIZE;
        p[10] = 16;
        p[11] = 1;
        for (int i = 0; i < 4; i++)
            p[12 + i] = revision >> (8 * i);
        p[7] = 8;
        return 0;
    }
    if (cmd == 1 || cmd == 2) {
        if (!n || n > 24 || offset + n > MIX_CONFIG_SIZE) {
            p[5] = 3;
            return 0;
        }
        if (cmd == 1) {
            uint8_t b[MIX_CONFIG_SIZE];
            mix_encode(c, b);
            memcpy(p + 8, b + offset, n);
            return 0;
        }
        if (offset == 0) {
            memset(s->received, 0, sizeof(s->received));
            s->active   = true;
            s->revision = revision;
            s->started  = now;
        }
        if (!s->active) {
            p[5] = 6;
            return 0;
        }
        memcpy(s->bytes + offset, p + 8, n);
        memset(s->received + offset, 1, n);
        return 0;
    }
    if (cmd == 3) {
        if (n != 4 || offset != 0) {
            p[5] = 3;
            return 0;
        }
        uint32_t expected = p[8] | (uint32_t)p[9] << 8 | (uint32_t)p[10] << 16 | (uint32_t)p[11] << 24;
        if (!s->active || s->revision != revision || expected != revision) {
            p[5] = 6;
            return 0;
        }
        s->active = false;
        for (unsigned i = 0; i < MIX_CONFIG_SIZE; i++)
            if (!s->received[i]) {
                p[5] = 3;
                return 0;
            }
        mix_config_t next;
        if (!mix_decode(&next, s->bytes)) {
            p[5] = 4;
            return 0;
        }
        if (!memcmp(c, &next, sizeof(next))) return 0;
        *c = next;
        return 1;
    }
    if (cmd == 4) return 2;
    if (cmd == 5) {
        if (n != 1 || p[8] > 1) {
            p[5] = 3;
            return 0;
        }
        mix_config_t next;
        mix_defaults(&next, p[8]);
        if (!memcmp(c, &next, sizeof(next))) return 0;
        *c = next;
        return 1;
    }
    if (cmd == 6) return 0; // Hardware integration fills read-only status.
    p[5] = 5;
    return 0;
}
