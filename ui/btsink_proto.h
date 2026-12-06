/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_BTSINK_PROTO_H
#define DISKOS_BTSINK_PROTO_H
/* Bluetooth DAC mode (the Disc as an A2DP sink for a phone): what the phone plays, read from BlueZ's
 * org.bluez.MediaPlayer1 (AVRCP controller) as dbus-monitor and dbus-send --print-reply print it. Pure: no I/O, no
 * LVGL (ui/tests/btsink_test.c). One parser reads all three shapes: PropertiesChanged signals, a GetAll reply and a
 * GetManagedObjects reply (only objects whose path holds "/player" count). */
#define BSK_TEXT 160
#define BSK_PATH 128
/* How long the A2DP transport may stream while the phone's player says paused / stopped (or has no player at all)
 * before the view stops showing that player's song and shows "Phone audio" instead: a Reel, a video, any app without
 * AVRCP metadata. Long enough for the phone to wind down the stream after a pause (Android keeps the transport active
 * for a few seconds after the music app pauses; the real figure is to be read on the Disc). */
#define BSK_STALE_MS 5000
#define BSK_DEVS 4
typedef struct {
    char title[BSK_TEXT], artist[BSK_TEXT], album[BSK_TEXT], status[24], path[BSK_PATH], name[64];
    long duration_ms, position_ms;
    int have_track;                 /* a Track was seen for this player */
    unsigned gen;                   /* +1 on every change a reader cares about */
    unsigned pos_gen;               /* +1 on every Position value (to restart the local clock) */
    unsigned track_gen;             /* +1 on every Track (a new song's metadata) */
    /* the A2DP stream (org.bluez.MediaTransport1, .../fdN): State "active" = audio is flowing, "idle" / "pending" */
    char transport[16], tp_path[BSK_PATH];
    /* the phones' names (org.bluez.Device1 Alias, else Name), from GetManagedObjects */
    struct { char path[BSK_PATH], alias[64]; } dev[BSK_DEVS];
    /* bsk_phone_audio()'s own memory */
    struct { int init, was_active, was_playing, suppressed, on; long arm_at; char ident[2 * BSK_TEXT]; } ev;
} bsk_state;
typedef struct {
    char path[BSK_PATH];            /* the object the message is about ("" = none we follow) */
    char key[48];
    int kind;                       /* BSK_K_*: what path is */
    int expect_key, in_msg, msg_ok; /* msg_ok: a signal about the path's own interface, or a reply */
    int first_string;               /* a signal's first string names the interface */
    int removed;                    /* an InterfacesRemoved signal: its object path is gone */
} bsk_parser;
enum { BSK_K_NONE = 0, BSK_K_PLAYER, BSK_K_TRANSPORT, BSK_K_DEVICE };
void bsk_init(bsk_state *s, bsk_parser *p);
/* one line of dbus-monitor or dbus-send output, without its newline */
void bsk_line(bsk_state *s, bsk_parser *p, const char *line);
/* Status "playing" (also "forward-seek", "reverse-seek") */
int bsk_playing(const bsk_state *s);
/* the position now: the last reported one, moved on by the time since while playing, held to the duration */
long bsk_position_now(const bsk_state *s, long ms_since_report);
/* the A2DP transport is streaming */
int bsk_transport_active(const bsk_state *s);
/* Is what comes out of the Disc something else than the player's song (a Reel, a video)? Call every tick with a
 * monotonic ms clock. 1 when the transport is active and either no player object is there, or the player has said
 * paused / stopped for BSK_STALE_MS with the stream still flowing. Back to 0 at once when the player plays, when a new
 * Track arrives (shown until the player next pauses or the stream next starts), or when the stream stops (the last
 * song then shows paused, as before). */
int bsk_phone_audio(bsk_state *s, long now_ms);
/* the phone's name for the device the player / transport belongs to ("" = unknown) */
const char *bsk_phone_name(const bsk_state *s);
#endif
