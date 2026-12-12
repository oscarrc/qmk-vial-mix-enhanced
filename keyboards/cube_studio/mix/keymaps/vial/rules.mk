VIA_ENABLE = yes
VIAL_ENABLE = yes
ENCODER_MAP_ENABLE = yes
SRC += mix_engine.c mix_trackpad.c
# Reserve two extra settings sectors; leave QMK's existing EEPROM at its old address.
LDFLAGS += -Wl,--defsym=FLASH_LEN=2080768
OPT_DEFS += -DMIX_ENHANCED
SRC += mix_protocol.c
