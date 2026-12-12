// SPDX-License-Identifier: GPL-2.0-or-later
#include "mix_trackpad.h"
#include "mix_protocol.h"
#include "drivers/sensors/cirque_pinnacle.h"
#include "transactions.h"
#include "mousekey.h"
#include "vial.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include <string.h>

#define V(n) config.value[MIX_##n]
#define JOURNAL_BASE (PICO_FLASH_SIZE_BYTES - 16384)
_Static_assert(MIX_RECORD_SIZE <= FLASH_PAGE_SIZE, "Settings exceed journal page");
static mix_config_t   config;
static mix_engine_t   engine;
static mix_protocol_t protocol;
static uint32_t       revision, changed_at, last_sync, last_activity;
static uint8_t        writer, saved_sector = 1, saved_page = 15;
static bool           ready, dirty, synchronized, force_commit, save_failed;
static uint16_t       sequence, consumed;
static mix_sample_t   sample;
static uint8_t        sensitivity = 255;
static uint32_t       auto_motion;
static bool           touchdown, calibrating;
static uint32_t       calibration_at, last_rpc;
static uint8_t        sync_stage[MIX_RECORD_SIZE], sync_received[MIX_RECORD_SIZE];
static uint32_t       sync_started;

extern bool cirque_pinnacle_set_adc_attenuation(uint8_t attenuation);
extern void RAP_ReadBytes(uint8_t address, uint8_t *data, uint8_t count);
extern void RAP_Write(uint8_t address, uint8_t data);
extern void cirque_pinnacle_clear_flags(void);
extern void cirque_pinnacle_enable_feed(bool enabled);

static void configure_auto(void) {
    auto_mouse_layer_off();
    set_auto_mouse_enable(false);
    set_auto_mouse_layer(V(LAYER));
    set_auto_mouse_timeout(V(TIMEOUT));
    set_auto_mouse_debounce(V(DEBOUNCE));
    set_auto_mouse_enable(V(AUTO) && V(ENABLED));
    auto_motion = 0;
}
static void applied(bool local) {
    if (local) {
        revision++;
        writer = is_keyboard_left() ? 0 : 1;
    }
    changed_at     = timer_read32();
    dirty          = true;
    synchronized   = false;
    bool precision = engine.precision, hold = engine.scroll_hold;
    mix_engine_reset(&engine);
    engine.precision   = precision;
    engine.scroll_hold = hold;
    engine.blocked     = true;
    configure_auto();
    // Release only sensor buttons. QMK merges mapped mouse buttons after this hook.
    report_mouse_t report = pointing_device_get_report();
    report.buttons        = 0;
    report.x = report.y = report.h = report.v = 0;
    pointing_device_set_report(report);
}
static const uint8_t *sector(unsigned n) {
    return (const uint8_t *)(XIP_BASE + JOURNAL_BASE + n * FLASH_SECTOR_SIZE);
}
static void load(void) {
    mix_defaults(&config, false);
    bool found = false;
    for (unsigned n = 0; n < 2; n++)
        for (unsigned page = 0; page < 16; page++) {
            mix_config_t c;
            uint32_t     rev;
            uint8_t      w;
            if (mix_record_decode(&c, &rev, &w, sector(n) + page * FLASH_PAGE_SIZE) && (!found || mix_revision_compare(rev, w, revision, writer) > 0)) {
                config       = c;
                revision     = rev;
                writer       = w;
                saved_sector = n;
                saved_page   = page;
                found        = true;
            }
        }
    ready     = true;
    last_sync = timer_read32() - 500;
    configure_auto();
}
static bool save(void) {
    uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xff, sizeof(page));
    mix_record_encode(&config, revision, writer, page);
    unsigned next = saved_sector, page_index = saved_page + 1;
    bool     erase = page_index >= 16;
    if (erase) {
        next ^= 1;
        page_index = 0;
    }
    // A partially programmed page after power loss must never be reused.
    if (!erase)
        for (unsigned i = 0; i < FLASH_PAGE_SIZE; i++)
            if (sector(next)[page_index * FLASH_PAGE_SIZE + i] != 0xff) {
                next ^= 1;
                page_index = 0;
                erase      = true;
                break;
            }
    uint32_t offset = JOURNAL_BASE + next * FLASH_SECTOR_SIZE + page_index * FLASH_PAGE_SIZE;
    uint32_t irq    = save_and_disable_interrupts();
    if (erase) flash_range_erase(JOURNAL_BASE + next * FLASH_SECTOR_SIZE, FLASH_SECTOR_SIZE);
    flash_range_program(offset, page, sizeof(page));
    restore_interrupts(irq);
    if (memcmp((const void *)(XIP_BASE + offset), page, MIX_RECORD_SIZE)) {
        save_failed  = true;
        changed_at   = timer_read32();
        force_commit = false;
        return false;
    }
    saved_sector = next;
    saved_page   = page_index;
    dirty = force_commit = save_failed = false;
    return true;
}

report_mouse_t mix_capture_sample(report_mouse_t report) {
    (void)report;
    if (is_keyboard_left()) return (report_mouse_t){0};
    // Initialization remains upstream. Attenuation changes avoid its blocking calibration loop.
    if (ready && sensitivity != V(SENSITIVITY)) {
        sensitivity = V(SENSITIVITY);
        if (cirque_pinnacle_set_adc_attenuation(sensitivity << 6)) {
            uint8_t cal = 0;
            RAP_ReadBytes(HOSTREG__CALCONFIG1, &cal, 1);
            RAP_Write(HOSTREG__CALCONFIG1, cal | HOSTREG__CALCONFIG1__CALIBRATE);
            calibration_at = timer_read32();
            calibrating    = true;
            sample.valid   = false;
            sequence++;
        } else if (!calibrating) {
            // Extended register access pauses the feed even when attenuation is already correct.
            cirque_pinnacle_enable_feed(true);
        }
    }
    if (calibrating) {
        uint8_t cal = 0;
        RAP_ReadBytes(HOSTREG__CALCONFIG1, &cal, 1);
        if ((cal & HOSTREG__CALCONFIG1__CALIBRATE) && timer_elapsed32(calibration_at) < 200) return (report_mouse_t){0};
        cirque_pinnacle_clear_flags();
        calibrating = false;
        cirque_pinnacle_enable_feed(true);
    }
    pinnacle_data_t p = cirque_pinnacle_read_data();
    if (p.valid) {
        cirque_pinnacle_scale_data(&p, 1024, 1024);
        if (p.touchDown) last_activity = timer_read32();
        sample = (mix_sample_t){.x = p.xValue, .y = p.yValue, .z = p.zValue, .touch = p.touchDown, .valid = true};
        sequence++;
    }
    return (report_mouse_t){0};
}
static void pack_sample(uint8_t *out) {
    memset(out, 0, 10);
    out[0] = sequence;
    out[1] = sequence >> 8;
    out[2] = sample.x;
    out[3] = sample.x >> 8;
    out[4] = sample.y;
    out[5] = sample.y >> 8;
    out[6] = sample.z;
    out[7] = sample.touch;
    out[8] = sample.valid;
}
static void rpc(uint8_t ilen, const void *in, uint8_t olen, void *out) {
    const uint8_t *p = in;
    uint8_t       *r = out;
    if (ilen == 4 && olen == 10 && p[0] == 0) {
        if (p[3]) last_activity = timer_read32();
        pack_sample(r);
        return;
    }
    if (ilen != 32 || olen != 32) return;
    memset(r, 0, 32);
    unsigned offset = p[1], n = p[2];
    if (p[3]) last_activity = timer_read32();
    if (p[0] == 0) {
        pack_sample(r);
        return;
    }
    if (p[0] == 1) {
        uint8_t record[MIX_RECORD_SIZE];
        mix_record_encode(&config, revision, writer, record);
        if (n <= 24 && offset + n <= MIX_RECORD_SIZE) memcpy(r + 4, record + offset, n);
        r[0] = 1;
        return;
    }
    if (p[0] == 2) {
        if (!n || n > 24 || offset + n > MIX_RECORD_SIZE) return;
        if (offset == 0) {
            memset(sync_received, 0, sizeof(sync_received));
            sync_started = timer_read32();
        }
        if (timer_elapsed32(sync_started) > 2000) return;
        memcpy(sync_stage + offset, p + 4, n);
        memset(sync_received + offset, 1, n);
        r[0] = 1;
        return;
    }
    if (p[0] == 3) {
        if (timer_elapsed32(sync_started) > 2000) return;
        for (unsigned i = 0; i < MIX_RECORD_SIZE; i++)
            if (!sync_received[i]) return;
        mix_config_t c;
        uint32_t     rev;
        uint8_t      w;
        if (!mix_record_decode(&c, &rev, &w, sync_stage)) return;
        int order = mix_revision_compare(rev, w, revision, writer);
        if (order > 0 || (order == 0 && memcmp(&c, &config, sizeof(c)) > 0)) {
            config   = c;
            revision = rev;
            writer   = w;
            applied(false);
        }
        memset(sync_received, 0, sizeof(sync_received));
        if (!memcmp(&c, &config, sizeof(c)) && rev == revision && w == writer) r[0] = 1;
        return;
    }
}
static bool exchange(uint8_t cmd, uint8_t off, uint8_t n, const uint8_t *bytes, uint8_t *reply) {
    uint8_t req[32] = {cmd, off, n, engine.touch || timer_elapsed32(last_activity) < 1000};
    if (bytes && n) memcpy(req + 4, bytes, n);
    return transaction_rpc_exec(MIX_RPC, 32, req, 32, reply);
}
// One bounded split exchange per service tick; never burst a full settings transfer.
static uint8_t  sync_phase, sync_offset;
static uint8_t  sync_remote[MIX_RECORD_SIZE], sync_local[MIX_RECORD_SIZE];
static uint32_t sync_revision;
static uint8_t  sync_writer;
static void     sync_settings(void) {
    uint8_t reply[32];
    if (sync_phase && (revision != sync_revision || writer != sync_writer)) sync_phase = 0;
    if (sync_phase == 0) {
        mix_record_encode(&config, revision, writer, sync_local);
        sync_revision = revision;
        sync_writer   = writer;
        if (!exchange(1, 0, 12, NULL, reply) || reply[0] != 1) goto failed;
        memcpy(sync_remote, reply + 4, 12);
        sync_phase = 1;
        return;
    }
    if (sync_phase == 1) {
        if (!exchange(1, MIX_RECORD_SIZE - 4, 4, NULL, reply) || reply[0] != 1) goto failed;
        memcpy(sync_remote + MIX_RECORD_SIZE - 4, reply + 4, 4);
        if (!memcmp(sync_remote, sync_local, 12) && !memcmp(sync_remote + MIX_RECORD_SIZE - 4, sync_local + MIX_RECORD_SIZE - 4, 4)) {
            synchronized = true;
            sync_phase   = 0;
            return;
        }
        synchronized = false;
        sync_offset  = 0;
        sync_phase   = 2;
        return;
    }
    unsigned n = MIX_RECORD_SIZE - sync_offset;
    if (n > 24) n = 24;
    if (sync_phase == 2) {
        if (!exchange(1, sync_offset, n, NULL, reply) || reply[0] != 1) goto failed;
        memcpy(sync_remote + sync_offset, reply + 4, n);
        sync_offset += n;
        if (sync_offset < MIX_RECORD_SIZE) return;
        mix_config_t c;
        uint32_t     rev;
        uint8_t      w;
        if (!mix_record_decode(&c, &rev, &w, sync_remote)) goto failed;
        int order = mix_revision_compare(rev, w, revision, writer);
        if (order > 0 || (order == 0 && memcmp(&c, &config, sizeof(c)) > 0)) {
            config   = c;
            revision = rev;
            writer   = w;
            applied(false);
            synchronized = true;
            sync_phase   = 0;
            return;
        }
        sync_offset = 0;
        sync_phase  = 3;
        return;
    }
    if (sync_phase == 3) {
        if (!exchange(2, sync_offset, n, sync_local + sync_offset, reply) || reply[0] != 1) goto failed;
        sync_offset += n;
        if (sync_offset >= MIX_RECORD_SIZE) sync_phase = 4;
        return;
    }
    synchronized = exchange(3, 0, 0, NULL, reply) && reply[0] == 1;
    sync_phase   = 0;
    return;
failed:
    synchronized = false;
    sync_phase   = 0;
}
void keyboard_post_init_user(void) {
    load();
    transaction_register_rpc(MIX_RPC, rpc);
}
void eeconfig_init_user(void) {
    if (!ready) load();
    mix_defaults(&config, false);
    applied(true);
    force_commit = true;
}
void housekeeping_task_user(void) {
    if (!ready) return;
    if (is_keyboard_master() && timer_elapsed32(last_sync) >= (sync_phase ? 20 : 500)) {
        last_sync = timer_read32();
        sync_settings();
    }
    // Flash persistence is deferred until no active input. Never run from HID or the sensor callback.
    if (dirty && (force_commit || timer_elapsed32(changed_at) >= 1000) && !engine.touch && !mousekey_get_report().buttons && timer_elapsed32(last_activity) >= 1000) save();
}
report_mouse_t pointing_device_task_user(report_mouse_t report) {
    if (!ready) return (report_mouse_t){0};
    mix_sample_t p   = sample;
    uint16_t     seq = sequence;
    if (is_keyboard_left()) {
        uint8_t reply[10], request[4] = {0, 0, 0, engine.touch || timer_elapsed32(last_activity) < 1000};
        if (transaction_rpc_exec(MIX_RPC, 4, request, 10, reply)) {
            last_rpc = timer_read32();
            seq      = reply[0] | (uint16_t)reply[1] << 8;
            p        = (mix_sample_t){.x = reply[2] | (uint16_t)reply[3] << 8, .y = reply[4] | (uint16_t)reply[5] << 8, .z = reply[6], .touch = reply[7], .valid = reply[8]};
        } else {
            p.valid = false;
            if (timer_elapsed32(last_rpc) > 150) {
                engine.cancelled = true;
                engine.touch = engine.dragging = engine.have_tap = false;
                engine.blocked                                   = true;
                synchronized                                     = false;
            }
        }
    }
    p.valid                = p.valid && seq != consumed;
    consumed               = seq;
    bool         was_touch = engine.touch;
    mix_output_t o         = mix_engine_step(&engine, &config, p, timer_read32(), mousekey_get_report().buttons != 0);
    touchdown              = (touchdown || (engine.touch && !was_touch)) && engine.touch;
    if (auto_mouse_allowed()) {
        auto_motion += abs(o.x) + abs(o.y) + abs(o.v) + abs(o.h);
        if (auto_motion > 65535) auto_motion = 65535;
    } else {
        auto_motion = 0;
        touchdown   = false;
    }
    report.x       = o.x;
    report.y       = o.y;
    report.v       = o.v;
    report.h       = o.h;
    report.buttons = o.buttons;
    if (engine.touch || o.buttons || o.x || o.y || o.h || o.v) last_activity = timer_read32();
    return report;
}
bool auto_mouse_allowed(void) {
    return (V(BASE_MASK) & ((uint16_t)1 << get_highest_layer(default_layer_state))) && V(ENABLED) && !(engine.typed && timer_elapsed32(engine.typing_at) < V(AUTO_DELAY) && !engine.dragging && !mousekey_get_report().buttons);
}
bool auto_mouse_activation(report_mouse_t report) {
    bool moved   = auto_motion != 0;
    bool trigger = (V(TRIGGER) != 1 && moved && auto_motion >= V(THRESHOLD)) || (V(TRIGGER) != 0 && touchdown);
    // Touchdown remains pending across QMK debounce ticks until consumed.
    if (trigger) {
        auto_motion = 0;
        touchdown   = false;
    }
    return trigger || mousekey_get_report().buttons || (auto_mouse_owns_layer() && V(KEEP_DRAG) && (engine.dragging || report.buttons)) || (auto_mouse_owns_layer() && V(KEEP_TOUCH) && engine.touch);
}
bool auto_mouse_cancel_on_keypress(void) {
    return V(CANCEL_KEY) && !engine.dragging && !mousekey_get_report().buttons;
}

static bool typing_key(uint16_t keycode, keyrecord_t *record) {
    if (!record->event.pressed || IS_MOUSEKEY(keycode) || (keycode >= KC_LCTL && keycode <= KC_RGUI)) return false;
    if (IS_QK_MOD_TAP(keycode)) return record->tap.count != 0;
    if (IS_QK_LAYER_TAP(keycode)) return record->tap.count != 0;
    if ((keycode >= QK_TO && keycode <= QK_LAYER_TAP_TOGGLE_MAX) || (keycode >= QK_ONE_SHOT_MOD && keycode <= QK_ONE_SHOT_MOD_MAX)) return false;
    return keycode < QK_USER;
}
bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    last_activity = timer_read32();
    if (typing_key(keycode, record)) mix_engine_type(&engine, last_activity);
    if (keycode < QK_USER || keycode > QK_USER + 13) return true;
    unsigned k = keycode - QK_USER;
    if (k == 5) {
        engine.precision = record->event.pressed;
        return false;
    }
    if (k == 6) {
        engine.scroll_hold = record->event.pressed;
        return false;
    }
    if (k == 13) {
        if (record->event.pressed)
            layer_on(V(LAYER));
        else
            layer_off(V(LAYER));
        return false;
    }
    if (!record->event.pressed) return false;
    mix_config_t previous = config;
    switch (k) {
        case 0:
            V(ENABLED) ^= 1;
            break;
        case 1:
            V(SPEED) = V(SPEED) > 290 ? 300 : V(SPEED) + 10;
            break;
        case 2:
            V(SPEED) = V(SPEED) < 35 ? 25 : V(SPEED) - 10;
            break;
        case 3:
            if (V(SENSITIVITY)) V(SENSITIVITY)--;
            break;
        case 4:
            if (V(SENSITIVITY) < 3) V(SENSITIVITY)++;
            break;
        case 7:
            V(TAP) ^= 1;
            break;
        case 8:
            V(NATURAL) ^= 1;
            break;
        case 9:
            V(AUTO) ^= 1;
            break;
        case 10:
            V(SCROLL) ^= 1;
            break;
        case 11:
            V(SCROLL_SPEED) = V(SCROLL_SPEED) > 290 ? 300 : V(SCROLL_SPEED) + 10;
            break;
        case 12:
            V(SCROLL_SPEED) = V(SCROLL_SPEED) < 35 ? 25 : V(SCROLL_SPEED) - 10;
            break;
    }
    if (memcmp(&previous, &config, sizeof(config))) applied(true);
    return false;
}
void raw_hid_receive_kb(uint8_t *data, uint8_t length) {
    int action = mix_protocol(&protocol, &config, revision, vial_unlocked, data, length, timer_read32());
    if (action == 1) applied(true);
    if (action == 2) force_commit = true;
    if (length == 32 && data[0] == 0x7d && data[5] == 0 && data[4] == 6) {
        memset(data + 8, 0, 24);
        data[7]  = 10;
        data[8]  = dirty;
        data[9]  = synchronized;
        data[10] = engine.touch;
        data[11] = engine.scrolling;
        data[12] = auto_mouse_owns_layer();
        data[13] = V(LAYER);
        data[14] = engine.dragging;
        data[15] = sensitivity;
        data[16] = save_failed;
        data[17] = calibrating;
    }
}

bool is_mouse_record_user(uint16_t keycode, keyrecord_t *record) {
    (void)record;
    return keycode == QK_USER + 5 || keycode == QK_USER + 6 || keycode == QK_USER + 13;
}
