/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host tests for btsink_proto.c: the phone's track from BlueZ's MediaPlayer1, as dbus-monitor and dbus-send print it. */
#include "btsink_proto.h"
#include <stdio.h>
#include <string.h>

static int fails, checks;
#define CHECK(c) do{ checks++; if(!(c)){ fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } }while(0)
#define STREQ(a,b) do{ checks++; if(strcmp((a),(b))){ fails++; fprintf(stderr, "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); } }while(0)

static void feed(bsk_state *s, bsk_parser *p, const char *text){
    char line[512];
    while(*text){
        size_t n = strcspn(text, "\n");
        if(n >= sizeof line) n = sizeof line - 1;
        memcpy(line, text, n); line[n] = 0;
        bsk_line(s, p, line);
        text += n; if(*text == '\n') text++;
    }
}
#define P0 "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF/player0"
static const char *SIG_TRACK =
    "signal time=1765000000.100 sender=:1.5 -> destination=(null destination) serial=40 path=" P0 "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
    "   string \"org.bluez.MediaPlayer1\"\n"
    "   array [\n"
    "      dict entry(\n"
    "         string \"Track\"\n"
    "         variant             array [\n"
    "               dict entry(\n"
    "                  string \"Title\"\n"
    "                  variant                      string \"夜に駆ける \"Live\"\"\n"
    "               )\n"
    "               dict entry(\n"
    "                  string \"Artist\"\n"
    "                  variant                      string \"YOASOBI\"\n"
    "               )\n"
    "               dict entry(\n"
    "                  string \"Album\"\n"
    "                  variant                      string \"THE BOOK\"\n"
    "               )\n"
    "               dict entry(\n"
    "                  string \"Duration\"\n"
    "                  variant                      uint32 261000\n"
    "               )\n"
    "               dict entry(\n"
    "                  string \"TrackNumber\"\n"
    "                  variant                      uint32 3\n"
    "               )\n"
    "            ]\n"
    "      )\n"
    "      dict entry(\n"
    "         string \"Status\"\n"
    "         variant             string \"playing\"\n"
    "      )\n"
    "   ]\n"
    "   array [\n"
    "   ]\n";
static const char *SIG_POS =
    "signal time=1765000003.000 sender=:1.5 -> destination=(null destination) serial=41 path=" P0 "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
    "   string \"org.bluez.MediaPlayer1\"\n"
    "   array [\n"
    "      dict entry(\n"
    "         string \"Position\"\n"
    "         variant             uint32 30000\n"
    "      )\n"
    "      dict entry(\n"
    "         string \"Status\"\n"
    "         variant             string \"paused\"\n"
    "      )\n"
    "   ]\n"
    "   array [\n"
    "   ]\n";
static const char *SIG_OTHER =   /* another interface on the same path: ignored */
    "signal time=1765000004.000 sender=:1.5 -> destination=(null destination) serial=42 path=" P0 "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
    "   string \"org.bluez.MediaFolder1\"\n"
    "   array [\n"
    "      dict entry(\n"
    "         string \"Name\"\n"
    "         variant             string \"/Filesystem\"\n"
    "      )\n"
    "   ]\n";
static const char *OBJS =
    "method return time=1765000000.050 sender=:1.5 -> destination=:1.90 serial=12 reply_serial=2\n"
    "   array [\n"
    "      dict entry(\n"
    "         object path \"/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF\"\n"
    "         array [\n"
    "            dict entry(\n"
    "               string \"org.bluez.Device1\"\n"
    "               array [\n"
    "                  dict entry(\n"
    "                     string \"Name\"\n"
    "                     variant                         string \"Pixel 8\"\n"
    "                  )\n"
    "               ]\n"
    "            )\n"
    "         ]\n"
    "      )\n"
    "      dict entry(\n"
    "         object path \"" P0 "\"\n"
    "         array [\n"
    "            dict entry(\n"
    "               string \"org.bluez.MediaPlayer1\"\n"
    "               array [\n"
    "                  dict entry(\n"
    "                     string \"Name\"\n"
    "                     variant                         string \"YouTube Music\"\n"
    "                  )\n"
    "                  dict entry(\n"
    "                     string \"Status\"\n"
    "                     variant                         string \"playing\"\n"
    "                  )\n"
    "                  dict entry(\n"
    "                     string \"Position\"\n"
    "                     variant                         uint32 5000\n"
    "                  )\n"
    "                  dict entry(\n"
    "                     string \"Track\"\n"
    "                     variant                         array [\n"
    "                           dict entry(\n"
    "                              string \"Title\"\n"
    "                              variant                                  string \"Idol\"\n"
    "                           )\n"
    "                           dict entry(\n"
    "                              string \"Duration\"\n"
    "                              variant                                  uint32 213000\n"
    "                           )\n"
    "                        ]\n"
    "                  )\n"
    "               ]\n"
    "            )\n"
    "         ]\n"
    "      )\n"
    "      dict entry(\n"
    "         object path \"" P0 "/Filesystem\"\n"
    "         array [\n"
    "            dict entry(\n"
    "               string \"org.bluez.MediaFolder1\"\n"
    "               array [\n"
    "                  dict entry(\n"
    "                     string \"Name\"\n"
    "                     variant                         string \"/Filesystem\"\n"
    "                  )\n"
    "               ]\n"
    "            )\n"
    "         ]\n"
    "      )\n"
    "   ]\n";

static const char *SIG_NOT_PROVIDED =   /* the phone's first report before its metadata (seen on the Disc, 1.0.1) */
    "signal time=1765000005.000 sender=:1.5 -> destination=(null destination) serial=43 path=" P0 "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
    "   string \"org.bluez.MediaPlayer1\"\n"
    "   array [\n"
    "      dict entry(\n"
    "         string \"Track\"\n"
    "         variant             array [\n"
    "               dict entry(\n"
    "                  string \"Title\"\n"
    "                  variant                      string \"Not Provided\"\n"
    "               )\n"
    "               dict entry(\n"
    "                  string \"Artist\"\n"
    "                  variant                      string \"Not Provided\"\n"
    "               )\n"
    "            ]\n"
    "      )\n"
    "   ]\n"
    "   array [\n"
    "   ]\n";
#define TP "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF/sep1/fd0"
static const char *tp_sig(const char *state){
    static char b[1024];
    snprintf(b, sizeof b,
        "signal time=1 sender=:1.5 -> destination=(null destination) serial=50 path=" TP "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
        "   string \"org.bluez.MediaTransport1\"\n"
        "   array [\n"
        "      dict entry(\n"
        "         string \"State\"\n"
        "         variant             string \"%s\"\n"
        "      )\n"
        "   ]\n"
        "   array [\n"
        "   ]\n", state);
    return b;
}
static const char *status_sig(const char *path, const char *status){
    static char b[1024];
    snprintf(b, sizeof b,
        "signal time=1 sender=:1.5 -> destination=(null destination) serial=51 path=%s; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
        "   string \"org.bluez.MediaPlayer1\"\n"
        "   array [\n"
        "      dict entry(\n"
        "         string \"Status\"\n"
        "         variant             string \"%s\"\n"
        "      )\n"
        "   ]\n", path, status);
    return b;
}
static const char *SIG_TRACK2 =
    "signal time=9 sender=:1.5 -> destination=(null destination) serial=60 path=" P0 "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
    "   string \"org.bluez.MediaPlayer1\"\n"
    "   array [\n"
    "      dict entry(\n"
    "         string \"Track\"\n"
    "         variant             array [\n"
    "               dict entry(\n"
    "                  string \"Title\"\n"
    "                  variant                      string \"Racing Into The Night\"\n"
    "               )\n"
    "            ]\n"
    "      )\n"
    "   ]\n";
static const char *REMOVED_P0 =
    "signal time=10 sender=:1.5 -> destination=(null destination) serial=70 path=/; interface=org.freedesktop.DBus.ObjectManager; member=InterfacesRemoved\n"
    "   object path \"" P0 "\"\n"
    "   array [\n"
    "      string \"org.bluez.MediaPlayer1\"\n"
    "   ]\n";
static const char *ADDED_P1 =
    "signal time=11 sender=:1.5 -> destination=(null destination) serial=71 path=/; interface=org.freedesktop.DBus.ObjectManager; member=InterfacesAdded\n"
    "   object path \"/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF/player1\"\n"
    "   array [\n"
    "      dict entry(\n"
    "         string \"org.bluez.MediaPlayer1\"\n"
    "         array [\n"
    "            dict entry(\n"
    "               string \"Name\"\n"
    "               variant                   string \"Podcasts\"\n"
    "            )\n"
    "            dict entry(\n"
    "               string \"Status\"\n"
    "               variant                   string \"playing\"\n"
    "            )\n"
    "         ]\n"
    "      )\n"
    "   ]\n";
static const char *OBJS_TP =   /* GetManagedObjects with the stream already flowing and the device's Alias */
    "method return time=1 sender=:1.5 -> destination=:1.90 serial=12 reply_serial=2\n"
    "   array [\n"
    "      dict entry(\n"
    "         object path \"/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF\"\n"
    "         array [\n"
    "            dict entry(\n"
    "               string \"org.bluez.Device1\"\n"
    "               array [\n"
    "                  dict entry(\n"
    "                     string \"Alias\"\n"
    "                     variant                         string \"Beedy's Pixel\"\n"
    "                  )\n"
    "                  dict entry(\n"
    "                     string \"Name\"\n"
    "                     variant                         string \"Pixel 8\"\n"
    "                  )\n"
    "               ]\n"
    "            )\n"
    "         ]\n"
    "      )\n"
    "      dict entry(\n"
    "         object path \"" TP "\"\n"
    "         array [\n"
    "            dict entry(\n"
    "               string \"org.bluez.MediaTransport1\"\n"
    "               array [\n"
    "                  dict entry(\n"
    "                     string \"State\"\n"
    "                     variant                         string \"active\"\n"
    "                  )\n"
    "               ]\n"
    "            )\n"
    "         ]\n"
    "      )\n"
    "   ]\n";
/* the Reel case (owner, 1.0.3): music paused on the phone, a video plays with no AVRCP metadata */
static void phone_audio_tests(void){
    bsk_state s; bsk_parser p;
    bsk_init(&s, &p);
    feed(&s, &p, OBJS);                                    /* YouTube Music, "Idol", playing */
    feed(&s, &p, OBJS_TP);
    STREQ(s.transport, "active"); STREQ(s.tp_path, TP);
    STREQ(s.name, "YouTube Music");                        /* the device's Name / Alias never become the player's */
    STREQ(bsk_phone_name(&s), "Beedy's Pixel");            /* the Alias wins over the Name */
    long t = 1000;
    CHECK(!bsk_phone_audio(&s, t));                         /* playing: its song */
    feed(&s, &p, status_sig(P0, "paused"));                /* the music app pauses, the stream keeps going */
    CHECK(!bsk_phone_audio(&s, t += 100));
    CHECK(!bsk_phone_audio(&s, t += BSK_STALE_MS - 200));  /* the phone winding the stream down after a pause */
    CHECK(bsk_phone_audio(&s, t += 200));                   /* still flowing: a Reel, not "Idol" */
    CHECK(bsk_phone_audio(&s, t += 60000));
    feed(&s, &p, tp_sig("idle"));                           /* the Reel stops: the last song, paused, as before */
    CHECK(!bsk_phone_audio(&s, t += 100));
    feed(&s, &p, tp_sig("active"));                         /* another video: armed again from the stream's start */
    CHECK(!bsk_phone_audio(&s, t += 100));
    CHECK(bsk_phone_audio(&s, t += BSK_STALE_MS));
    feed(&s, &p, status_sig(P0, "playing"));               /* the music app plays again: with nothing polling, its Status is believed */
    CHECK(!bsk_phone_audio(&s, t += 10));
    feed(&s, &p, status_sig(P0, "paused"));
    CHECK(!bsk_phone_audio(&s, t += 10));                   /* (the ticks run every 250 ms) */
    CHECK(bsk_phone_audio(&s, t += BSK_STALE_MS));
    feed(&s, &p, SIG_TRACK2);                               /* a new Track while paused: shown */
    CHECK(!bsk_phone_audio(&s, t += 10));
    CHECK(!bsk_phone_audio(&s, t += BSK_STALE_MS - 100));
    CHECK(bsk_phone_audio(&s, t += 200));                   /* ... until the stream has flowed BSK_STALE_MS with it paused */
    feed(&s, &p, status_sig(P0, "stopped"));
    CHECK(bsk_phone_audio(&s, t += 10));                    /* "stopped" changes nothing */
    feed(&s, &p, tp_sig("idle")); bsk_phone_audio(&s, t += 10);
    feed(&s, &p, tp_sig("active"));
    CHECK(!bsk_phone_audio(&s, t += 10));
    CHECK(bsk_phone_audio(&s, t += BSK_STALE_MS));          /* stopped + streaming for 5 s */
    /* the player object is dropped while sound flows: nothing of its song is left, "Phone audio" at once */
    feed(&s, &p, REMOVED_P0);
    STREQ(s.path, ""); STREQ(s.title, "");
    CHECK(bsk_phone_audio(&s, t += 10));
    STREQ(bsk_phone_name(&s), "Beedy's Pixel");             /* named from the stream's device */
    /* the phone addresses another player (player0 -> player1), playing: followed, its view at once */
    feed(&s, &p, ADDED_P1);
    STREQ(s.path, "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF/player1"); STREQ(s.name, "Podcasts");
    STREQ(s.transport, "active");                           /* the stream survives the switch */
    CHECK(!bsk_phone_audio(&s, t += 10));
    /* the stream object itself goes */
    feed(&s, &p,
        "signal time=12 sender=:1.5 -> destination=(null destination) serial=72 path=/; interface=org.freedesktop.DBus.ObjectManager; member=InterfacesRemoved\n"
        "   object path \"" TP "\"\n"
        "   array [\n"
        "      string \"org.bluez.MediaTransport1\"\n"
        "   ]\n");
    STREQ(s.transport, "");
    feed(&s, &p, status_sig("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF/player1", "paused"));
    CHECK(!bsk_phone_audio(&s, t += 3 * BSK_STALE_MS));     /* no stream: never "Phone audio" */
    /* a transport signal for another interface on the fd path is ignored */
    bsk_init(&s, &p);
    feed(&s, &p,
        "signal time=13 sender=:1.5 -> destination=(null destination) serial=73 path=" TP "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
        "   string \"org.bluez.MediaPlayer1\"\n"
        "   array [\n"
        "      dict entry(\n"
        "         string \"State\"\n"
        "         variant             string \"active\"\n"
        "      )\n"
        "   ]\n");
    STREQ(s.transport, ""); STREQ(s.path, "");
}
/* a PropertiesChanged with Status and Position, as the phone sent them during Reels (disc-boot3.log, 1.0.4) */
static const char *sp_sig(const char *status, long pos){
    static char b[1024];
    snprintf(b, sizeof b,
        "signal time=1 sender=:1.5 -> destination=(null destination) serial=52 path=" P0 "; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
        "   string \"org.bluez.MediaPlayer1\"\n"
        "   array [\n"
        "      dict entry(\n"
        "         string \"Status\"\n"
        "         variant             string \"%s\"\n"
        "      )\n"
        "      dict entry(\n"
        "         string \"Position\"\n"
        "         variant             uint32 %ld\n"
        "      )\n"
        "   ]\n", status, pos);
    return b;
}
/* the GetManagedObjects poll's reply: the stream and the player (BlueZ's Position: moved on by itself while playing) */
static void poll(bsk_state *s, const char *tp_state, const char *status, long pos, long now){
    char b[2048];
    snprintf(b, sizeof b,
        "method return time=1 sender=:1.5 -> destination=:1.90 serial=12 reply_serial=2\n"
        "   array [\n"
        "      dict entry(\n"
        "         object path \"" TP "\"\n"
        "         array [\n"
        "            dict entry(\n"
        "               string \"org.bluez.MediaTransport1\"\n"
        "               array [\n"
        "                  dict entry(\n"
        "                     string \"State\"\n"
        "                     variant                         string \"%s\"\n"
        "                  )\n"
        "               ]\n"
        "            )\n"
        "         ]\n"
        "      )\n"
        "      dict entry(\n"
        "         object path \"" P0 "\"\n"
        "         array [\n"
        "            dict entry(\n"
        "               string \"org.bluez.MediaPlayer1\"\n"
        "               array [\n"
        "                  dict entry(\n"
        "                     string \"Status\"\n"
        "                     variant                         string \"%s\"\n"
        "                  )\n"
        "                  dict entry(\n"
        "                     string \"Position\"\n"
        "                     variant                         uint32 %ld\n"
        "                  )\n"
        "               ]\n"
        "            )\n"
        "         ]\n"
        "      )\n"
        "   ]\n", tp_state, status, pos);
    bsk_parser pp; memset(&pp, 0, sizeof pp);
    bsk_poll_begin(s); feed(s, &pp, b); bsk_poll_end(s, now);
}
/* 1.0.5: the owner's Reels log. The music app's Status flaps playing / paused with Position frozen near 9086 ms while a
 * Reel's audio flows; 1.0.4 went back to the song on every "playing". */
static void reels_tests(void){
    bsk_state s; bsk_parser p;
    bsk_init(&s, &p);
    feed(&s, &p, OBJS); feed(&s, &p, OBJS_TP);             /* "Idol" playing, the stream active */
    long t = 1000, pos = 5000;
    int on_at = -1, off_after = 0;
    /* real music for 20 s: Position (polled every second, BlueZ moving it on) runs with the clock: never Phone audio */
    for(int i = 0; i < 80; i++){
        t += 250;
        if(i % 4 == 0){ pos += 1000; poll(&s, "active", "playing", pos, t); }
        if(bsk_phone_audio(&s, t)){ on_at = i; break; }
    }
    CHECK(on_at < 0);
    /* the user opens Instagram: the flapping starts, Position frozen at 9086 (+-1); the poll reads BlueZ's value, moved
     * on a little while the last Status said playing */
    long frozen = 9086; long last_change = t; int playing = 0, on = 0, first_on = -1;
    feed(&s, &p, sp_sig("paused", frozen));
    for(int i = 0; i < 240; i++){                           /* 60 s of Reels */
        t += 250;
        if(i % 3 == 0){                                     /* a flip every 750 ms */
            playing = !playing; last_change = t;
            feed(&s, &p, sp_sig(playing ? "playing" : "paused", frozen + (i % 2)));
        }
        if(i % 4 == 0) poll(&s, "active", playing ? "playing" : "paused", frozen + (playing ? t - last_change : 0), t);
        int v = bsk_phone_audio(&s, t);
        if(v && first_on < 0) first_on = i;
        if(first_on >= 0 && !v) off_after++;
        on = v;
    }
    CHECK(first_on >= 0 && first_on * 250 <= BSK_STALE_MS + 500);   /* Phone audio within about 5 s */
    CHECK(off_after == 0);                                  /* and it stays, whatever the Status says */
    CHECK(on);
    /* longer "playing" stints (2 s) with BlueZ moving Position on, then back to the frozen value: still Phone audio */
    off_after = 0;
    for(int i = 0; i < 160; i++){
        t += 250;
        int phase = i % 12;                                 /* 2 s playing, 1 s paused */
        if(phase == 0){ last_change = t; feed(&s, &p, sp_sig("playing", frozen)); }
        if(phase == 8){ feed(&s, &p, sp_sig("paused", frozen)); }
        if(i % 4 == 0) poll(&s, "active", phase < 8 ? "playing" : "paused", frozen + (phase < 8 ? t - last_change : 0), t);
        if(!bsk_phone_audio(&s, t)) off_after++;
    }
    CHECK(off_after == 0);
    /* the phone says playing, steady, with a frozen Position (polls read the same value): Phone audio too */
    bsk_init(&s, &p); feed(&s, &p, OBJS); feed(&s, &p, OBJS_TP);
    t = 1000; on_at = -1;
    for(int i = 0; i < 40; i++){
        t += 250;
        if(i % 4 == 0) poll(&s, "active", "playing", 5000, t);
        if(bsk_phone_audio(&s, t)){ on_at = i; break; }
    }
    CHECK(on_at >= 0 && on_at * 250 >= BSK_FROZEN_MS - 250 && on_at * 250 <= BSK_FROZEN_MS + 1000);
    /* the user goes back to the music app and plays: Position runs again: the song once it ran BSK_PROGRESS_MS */
    pos = 5000; int off_at = -1;
    feed(&s, &p, sp_sig("playing", pos));
    long start = t;
    for(int i = 0; i < 40; i++){
        t += 250;
        if(i % 4 == 3) poll(&s, "active", "playing", pos + (t - start), t);
        if(!bsk_phone_audio(&s, t)){ off_at = i; break; }
    }
    CHECK(off_at >= 0 && (off_at + 1) * 250 >= BSK_PROGRESS_MS && (off_at + 1) * 250 <= BSK_PROGRESS_MS + 1500);
    /* a real start from a paused song while the stream flows: no Phone audio flash on the way */
    bsk_init(&s, &p); feed(&s, &p, OBJS); feed(&s, &p, OBJS_TP);
    feed(&s, &p, sp_sig("paused", 20000));
    t = 1000; bsk_phone_audio(&s, t);
    feed(&s, &p, tp_sig("idle")); bsk_phone_audio(&s, t += 250);
    feed(&s, &p, tp_sig("active")); feed(&s, &p, sp_sig("playing", 20000)); start = t;
    int flashes = 0;
    for(int i = 0; i < 60; i++){
        t += 250;
        if(i % 4 == 2) poll(&s, "active", "playing", 20000 + (t - start), t);
        flashes += bsk_phone_audio(&s, t);
    }
    CHECK(flashes == 0);
    /* the stream object vanishes without a signal: the poll notices, the last song shows paused */
    poll(&s, "active", "playing", 40000, t += 250);
    STREQ(s.transport, "active");
    {
        bsk_parser pp; memset(&pp, 0, sizeof pp);
        bsk_poll_begin(&s);
        feed(&s, &pp, "method return time=1 sender=:1.5 -> destination=:1.90 serial=13 reply_serial=2\n   array [\n   ]\n");
        bsk_poll_end(&s, t += 250);
    }
    STREQ(s.transport, ""); STREQ(s.path, "");
    CHECK(!bsk_phone_audio(&s, t += 250));
}
int main(void){
    bsk_state s; bsk_parser p;
    bsk_init(&s, &p);
    /* GetManagedObjects: the player object only (not the device's Name, not the folder under the player) */
    feed(&s, &p, OBJS);
    STREQ(s.path, P0);
    STREQ(s.name, "YouTube Music");
    STREQ(s.title, "Idol");
    CHECK(s.duration_ms == 213000 && s.position_ms == 5000);
    CHECK(bsk_playing(&s));
    CHECK(bsk_position_now(&s, 2000) == 7000);
    /* a new track: the old fields go, the new ones come (a title with quotes inside, raw as dbus-monitor prints it) */
    unsigned g = s.gen;
    feed(&s, &p, SIG_TRACK);
    STREQ(s.title, "夜に駆ける \"Live\"");
    STREQ(s.artist, "YOASOBI");
    STREQ(s.album, "THE BOOK");
    CHECK(s.duration_ms == 261000);
    CHECK(s.gen > g);
    /* position and pause */
    unsigned pg = s.pos_gen;
    feed(&s, &p, SIG_POS);
    CHECK(s.position_ms == 30000 && s.pos_gen == pg + 1);
    CHECK(!bsk_playing(&s));
    CHECK(bsk_position_now(&s, 5000) == 30000);           /* paused: the clock holds */
    STREQ(s.title, "夜に駆ける \"Live\"");                 /* a Position change keeps the track */
    /* another interface's PropertiesChanged on the same path changes nothing */
    g = s.gen;
    feed(&s, &p, SIG_OTHER);
    CHECK(s.gen == g);
    STREQ(s.name, "YouTube Music");
    /* the clock never runs past the end */
    strcpy(s.status, "playing");
    CHECK(bsk_position_now(&s, 10000000) == 261000);
    /* a second phone's player: followed, from a clean state */
    bsk_parser p2; memset(&p2, 0, sizeof p2);
    feed(&s, &p2,
        "signal time=1 sender=:1.9 -> destination=(null destination) serial=1 path=/org/bluez/hci0/dev_11_22_33_44_55_66/player1; interface=org.freedesktop.DBus.Properties; member=PropertiesChanged\n"
        "   string \"org.bluez.MediaPlayer1\"\n"
        "   array [\n"
        "      dict entry(\n"
        "         string \"Status\"\n"
        "         variant             string \"stopped\"\n"
        "      )\n"
        "   ]\n");
    STREQ(s.path, "/org/bluez/hci0/dev_11_22_33_44_55_66/player1");
    STREQ(s.title, "");
    STREQ(s.status, "stopped");
    /* a GetAll reply: about the player we know */
    feed(&s, &p2,
        "method return time=2 sender=:1.9 -> destination=:1.91 serial=3 reply_serial=2\n"
        "   array [\n"
        "      dict entry(\n"
        "         string \"Track\"\n"
        "         variant             array [\n"
        "               dict entry(\n"
        "                  string \"Title\"\n"
        "                  variant                      string \"Podcast 12\"\n"
        "               )\n"
        "            ]\n"
        "      )\n"
        "   ]\n");
    STREQ(s.title, "Podcast 12");
    /* "Not Provided" is AVRCP's empty: never shown (the view falls back to the player's name or "Phone") */
    feed(&s, &p, SIG_NOT_PROVIDED);
    STREQ(s.title, ""); STREQ(s.artist, "");
    phone_audio_tests();
    reels_tests();
    printf("btsink_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
