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
    printf("btsink_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
