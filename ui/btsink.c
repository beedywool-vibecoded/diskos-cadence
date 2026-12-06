/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bluetooth DAC mode (Modes > "Bluetooth DAC", source 2, work mode 0657…06: the stock player is an A2DP sink and
 * the phone's audio comes out of the Disc). The stock stack runs `bluetoothd --plugin=a2dp,avrcp`, so BlueZ's AVRCP
 * controller publishes the phone's player as org.bluez.MediaPlayer1 on the system bus
 * (/org/bluez/hci0/dev_<mac>/playerN: Track {Title, Artist, Album, Duration}, Status, Position).
 *
 * This module is on its own: while the source is Bluetooth DAC it watches those objects (a dbus-monitor
 * child for PropertiesChanged, dbus-send for the first GetManagedObjects / GetAll), and publishes what the phone
 * plays as the playback facade's PB_SRC_BTSINK view, so Now Playing, Home, the saver, Cover only's turning and the
 * play key show the phone's song. Play/pause, next and previous go back to the phone (MediaPlayer1.Play, Pause, Next,
 * Previous). Seeking is refused (AVRCP 1.5 has no absolute seek); the volume stays the Disc's own (playback.c).
 * No cover: AVRCP cover art (BIP over OBEX) needs obexd, which V2.57 does not ship; Now Playing shows its placeholder.
 * Everything runs on the UI thread from btsink_tick() and never blocks (children with nonblocking pipes). */
#include "btsink.h"
#include "btsink_proto.h"
#include "playback.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DBUS_MONITOR "/usr/bin/dbus-monitor"
#define DBUS_SEND "/usr/bin/dbus-send"
#define LOG(...) do { fprintf(stderr, "btsink: " __VA_ARGS__); fputc('\n', stderr); fflush(stderr); } while(0)

int ui_get_source_mode(void);
#define SOURCE_BT_SINK 2           /* main.c source_send(): 0657000C0006 */

typedef struct { pid_t pid; int fd; size_t len; char line[1024]; bsk_parser p; } child_t;
static child_t g_mon = { -1, -1 }, g_q = { -1, -1 };
static pid_t g_reap[6];
static bsk_state g_s;
static int g_active, g_published, g_phone;
static int64_t g_mon_retry, g_pos_t, g_query_t;
static unsigned g_pos_gen, g_seen_gen;
static char g_queried[BSK_PATH];
static int g_test_mode = -1;      /* preview: DISKOS_PREVIEW_BTSINK=1 stands for the source switch */

static int64_t now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static void reap(void){
    for(unsigned i = 0; i < sizeof g_reap / sizeof g_reap[0]; i++)
        if(g_reap[i] > 0 && waitpid(g_reap[i], NULL, WNOHANG) != 0) g_reap[i] = 0;
}
static void reap_later(pid_t pid){
    for(unsigned i = 0; i < sizeof g_reap / sizeof g_reap[0]; i++) if(g_reap[i] <= 0){ g_reap[i] = pid; return; }
    waitpid(pid, NULL, 0);   /* full: these exit at once */
}
/* fork + exec with stdout on a nonblocking pipe (want_out) or /dev/null */
static pid_t spawn(const char *bin, char *const argv[], int *out_fd){
    int p[2] = { -1, -1 };
    if(access(bin, X_OK)) return -1;
    if(out_fd && pipe2(p, O_CLOEXEC)) return -1;
    pid_t owner = getpid(), pid = fork();
    if(pid < 0){ if(out_fd){ close(p[0]); close(p[1]); } return -1; }
    if(!pid){
        if(prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != owner) _exit(126);
        int nul = open("/dev/null", O_RDWR);
        dup2(out_fd ? p[1] : nul, 1);
        if(nul >= 0){ dup2(nul, 0); dup2(nul, 2); }
        for(int fd = 3; fd < 1024; fd++) close(fd);
        execv(bin, argv);
        _exit(127);
    }
    if(out_fd){ close(p[1]); fcntl(p[0], F_SETFL, O_NONBLOCK); *out_fd = p[0]; }
    return pid;
}
static void child_stop(child_t *c){
    if(c->pid > 0){ kill(c->pid, SIGTERM); reap_later(c->pid); }
    if(c->fd >= 0) close(c->fd);
    c->pid = -1; c->fd = -1; c->len = 0;
}
/* reads what is there; 1 = the child ended */
static int child_read(child_t *c){
    for(;;){
        char b[1024];
        ssize_t n = read(c->fd, b, sizeof b);
        if(n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
        if(n <= 0){
            if(c->len){ c->line[c->len] = 0; bsk_line(&g_s, &c->p, c->line); c->len = 0; }
            return 1;
        }
        for(ssize_t i = 0; i < n; i++){
            if(b[i] == '\n'){ c->line[c->len] = 0; bsk_line(&g_s, &c->p, c->line); c->len = 0; }
            else if(c->len < sizeof c->line - 1) c->line[c->len++] = b[i];
        }
    }
}
/* an object path BlueZ gave us, checked before it goes on a command line (no shell, but still) */
static int path_ok(const char *p){
    if(strncmp(p, "/org/bluez/", 11)) return 0;
    for(; *p; p++) if(!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '/')) return 0;
    return 1;
}
static void query_start(const char *player){
    if(g_q.pid > 0) return;
    char dest[] = "--dest=org.bluez", pr[] = "--print-reply", sys[] = "--system", tmo[] = "--reply-timeout=3000";
    char path[BSK_PATH], iface[] = "string:org.bluez.MediaPlayer1";
    char getall[] = "org.freedesktop.DBus.Properties.GetAll", objs[] = "org.freedesktop.DBus.ObjectManager.GetManagedObjects", root[] = "/";
    if(player && player[0]){
        snprintf(path, sizeof path, "%s", player);
        char *const argv[] = { "dbus-send", sys, pr, tmo, dest, path, getall, iface, NULL };
        g_q.pid = spawn(DBUS_SEND, argv, &g_q.fd);
        snprintf(g_queried, sizeof g_queried, "%s", player);
    } else {
        char *const argv[] = { "dbus-send", sys, pr, tmo, dest, root, objs, NULL };
        g_q.pid = spawn(DBUS_SEND, argv, &g_q.fd);
    }
    memset(&g_q.p, 0, sizeof g_q.p); g_q.len = 0;
    g_query_t = now_ms();
}
static void monitor_start(void){
    char sys[] = "--system";
    char rule[] = "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',"
                  "arg0='org.bluez.MediaPlayer1'";
    char rule_tp[] = "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',"
                     "arg0='org.bluez.MediaTransport1'";   /* the A2DP stream: State active / idle */
    char rule_om[] = "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager'";   /* players come and go */
    char *const argv[] = { "dbus-monitor", sys, rule, rule_tp, rule_om, NULL };
    g_mon.pid = spawn(DBUS_MONITOR, argv, &g_mon.fd);
    memset(&g_mon.p, 0, sizeof g_mon.p); g_mon.len = 0;
    if(g_mon.pid > 0) LOG("watching the phone's player (pid %d)", (int)g_mon.pid);
}
static void publish(void){
    int phone = bsk_phone_audio(&g_s, (long)now_ms());
    if(phone != g_phone){
        g_phone = phone;
        LOG("%s", phone ? "phone audio: the stream flows with the player paused or gone (a video, a Reel): its song is not shown"
                        : "the player's song again");
    }
    if(!g_s.path[0] && !phone){ if(g_published){ playback_set_remote(PB_SRC_BTSINK, NULL); g_published = 0; } return; }
    pb_remote_state r; memset(&r, 0, sizeof r);
    r.active = 1;
    r.v.have_track = 1;
    if(phone){                                                    /* a neutral view: no stale song, no progress */
        const char *who = bsk_phone_name(&g_s);
        snprintf(r.v.title, sizeof r.v.title, "Phone audio");
        snprintf(r.v.artist, sizeof r.v.artist, "%s", who[0] ? who : "Bluetooth");
        snprintf(r.v.path, sizeof r.v.path, "bt:phone");
        r.v.playing = 1;                                          /* sound is coming out */
        snprintf(r.v.dest, sizeof r.v.dest, "Bluetooth");
        if(playback_set_remote(PB_SRC_BTSINK, &r) == 0) g_published = 1;
        return;
    }
    snprintf(r.v.title, sizeof r.v.title, "%s", g_s.title[0] ? g_s.title : g_s.name[0] ? g_s.name : "Phone");
    snprintf(r.v.artist, sizeof r.v.artist, "%s", g_s.artist);
    snprintf(r.v.album, sizeof r.v.album, "%s", g_s.album);
    snprintf(r.v.path, sizeof r.v.path, "bt:%s", g_s.path);      /* no file: no cover, no favourite */
    r.v.duration_ms = g_s.duration_ms;
    r.v.position_ms = bsk_position_now(&g_s, (long)(now_ms() - g_pos_t));
    r.v.playing = bsk_playing(&g_s);
    snprintf(r.v.dest, sizeof r.v.dest, "Bluetooth");
    if(playback_set_remote(PB_SRC_BTSINK, &r) == 0) g_published = 1;
}
static void go_inactive(void){
    child_stop(&g_mon); child_stop(&g_q);
    if(g_published){ playback_set_remote(PB_SRC_BTSINK, NULL); g_published = 0; }
    bsk_init(&g_s, NULL); g_queried[0] = 0; g_active = 0; g_phone = 0;
    LOG("off");
}
static int sink(pb_cmd cmd, long arg){
    (void)arg;
    if(!g_active || !path_ok(g_s.path)) return -1;
    if(g_phone && cmd != PB_CMD_TOGGLE) return -1;     /* "Phone audio": the player's next / previous would act on a song not heard */
    /* "Phone audio": only Pause (to whatever the phone routes it to); a Play would start the paused song over the video */
    const char *m = cmd == PB_CMD_TOGGLE ? (g_phone || bsk_playing(&g_s) ? "org.bluez.MediaPlayer1.Pause" : "org.bluez.MediaPlayer1.Play")
                  : cmd == PB_CMD_NEXT ? "org.bluez.MediaPlayer1.Next" : cmd == PB_CMD_PREV ? "org.bluez.MediaPlayer1.Previous" : NULL;
    if(!m) return -1;                                  /* seek: AVRCP has none; the volume is the Disc's own */
    char sys[] = "--system", typ[] = "--type=method_call", dest[] = "--dest=org.bluez", path[BSK_PATH], meth[64];
    snprintf(path, sizeof path, "%s", g_s.path); snprintf(meth, sizeof meth, "%s", m);
    char *const argv[] = { "dbus-send", sys, typ, dest, path, meth, NULL };
    pid_t pid = spawn(DBUS_SEND, argv, NULL);
    if(pid <= 0) return -1;
    reap_later(pid);
    LOG("%s", strrchr(m, '.') + 1);
    if(cmd == PB_CMD_TOGGLE && !g_phone){              /* show it at once; the phone's Status confirms or corrects it */
        long p = bsk_position_now(&g_s, (long)(now_ms() - g_pos_t));
        snprintf(g_s.status, sizeof g_s.status, "%s", bsk_playing(&g_s) ? "paused" : "playing");
        g_s.position_ms = p; g_pos_t = now_ms();
        publish();
    }
    return 0;
}
void btsink_init(void){
    bsk_init(&g_s, NULL);
    playback_set_remote_sink(PB_SRC_BTSINK, sink);
}
int btsink_active(void){ return g_active; }
int btsink_phone_audio(void){ return g_active && g_phone; }
void btsink_tick(void){
    reap();
    if(g_test_mode < 0) g_test_mode = getenv("DISKOS_PREVIEW_BTSINK") != NULL;
    int want = ui_get_source_mode() == SOURCE_BT_SINK || g_test_mode;
    if(!want){ if(g_active) go_inactive(); return; }
    int64_t t = now_ms();
    if(!g_active){ g_active = 1; g_mon_retry = 0; LOG("on: Bluetooth DAC"); query_start(NULL); }
    if(g_mon.pid <= 0 && t >= g_mon_retry){ g_mon_retry = t + 30000; monitor_start(); }
    char before[BSK_PATH]; snprintf(before, sizeof before, "%s", g_s.path);
    if(g_mon.fd >= 0 && child_read(&g_mon)){ LOG("the monitor ended: tried again in 30 s"); child_stop(&g_mon); }
    if(g_q.fd >= 0 && child_read(&g_q)) child_stop(&g_q);
    else if(g_q.pid > 0 && t - g_query_t > 5000) child_stop(&g_q);
    /* a player we know only from a signal: its whole state once */
    if(g_s.path[0] && strcmp(g_queried, g_s.path) && g_q.pid <= 0) query_start(g_s.path);
    if(strcmp(before, g_s.path)) LOG("player %s", g_s.path[0] ? g_s.path : "(none)");
    if(g_s.pos_gen != g_pos_gen){ g_pos_gen = g_s.pos_gen; g_pos_t = t; }
    {   /* the clock runs from the moment the player starts: a paused Position is not moved on by the time paused */
        static int was_playing;
        int pl = bsk_playing(&g_s);
        if(pl && !was_playing) g_pos_t = t;
        was_playing = pl;
    }
    if(g_s.gen != g_seen_gen){
        g_seen_gen = g_s.gen;
        LOG("%s: \"%s\" by \"%s\" (%s) %ld/%ld ms", g_s.status[0] ? g_s.status : "?", g_s.title, g_s.artist, g_s.album,
            g_s.position_ms, g_s.duration_ms);
    }
    publish();
}
