/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_BTSINK_PROTO_H
#define DISKOS_BTSINK_PROTO_H
/* Bluetooth DAC mode (the Disc as an A2DP sink for a phone): what the phone plays, read from BlueZ's
 * org.bluez.MediaPlayer1 (AVRCP controller) as dbus-monitor and dbus-send --print-reply print it. Pure: no I/O, no
 * LVGL (ui/tests/btsink_test.c). One parser reads all three shapes: PropertiesChanged signals, a GetAll reply and a
 * GetManagedObjects reply (only objects whose path holds "/player" count). */
#define BSK_TEXT 160
#define BSK_PATH 128
typedef struct {
    char title[BSK_TEXT], artist[BSK_TEXT], album[BSK_TEXT], status[24], path[BSK_PATH], name[64];
    long duration_ms, position_ms;
    int have_track;                 /* a Track was seen for this player */
    unsigned gen;                   /* +1 on every change a reader cares about */
    unsigned pos_gen;               /* +1 on every Position value (to restart the local clock) */
} bsk_state;
typedef struct {
    char path[BSK_PATH];            /* the object the message is about ("" = not a player) */
    char key[48];
    int expect_key, in_msg, msg_ok; /* msg_ok: a signal about org.bluez.MediaPlayer1 or a reply */
    int first_string;               /* a signal's first string names the interface */
} bsk_parser;
void bsk_init(bsk_state *s, bsk_parser *p);
/* one line of dbus-monitor or dbus-send output, without its newline */
void bsk_line(bsk_state *s, bsk_parser *p, const char *line);
/* Status "playing" (also "forward-seek", "reverse-seek") */
int bsk_playing(const bsk_state *s);
/* the position now: the last reported one, moved on by the time since while playing, held to the duration */
long bsk_position_now(const bsk_state *s, long ms_since_report);
#endif
