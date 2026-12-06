/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Host preview only (never in the device build): the walls around the real UI when it runs on a PC.
 *
 * preview.mk links with -Wl,--wrap=<call> for every call below, so the UI's own code reaches these first:
 * - paths: every absolute path is moved under $DISKOS_PREVIEW_ROOT (the sandbox made by mksandbox.py), so the UI
 *   reads and writes a fake /usr/data, /tmp/sdcard, /sys and /dev and never this PC's. A few read-only kernel files
 *   (/proc/self, /dev/urandom, the time zone) are passed through.
 * - programs: exec only runs files inside the sandbox (only the preview build of diskos-artdec is there), so a
 *   `sh -c`, wpa_cli, hwclock or reboot just fails as "not found". system() and popen() never start anything.
 * - network: socket() is refused (Wi-Fi control, weather, Cast, AirPlay all see "no network"); with
 *   DISKOS_PREVIEW_NET=1, TCP to this PC's loopback only (the Cadence app against tools/cadence_mock.py).
 * - signals: kill() only reaches this process and its own children.
 * - message queues: /ui and /player get a per-process name, shared with preview/fake_player.c.
 * - touch: lv_evdev_create() returns the preview pointer (display.c) instead of opening /dev/input.
 * The same file is linked into the preview diskos-artdec (DISKOS_PREVIEW_HELPER), which has no LVGL. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <mqueue.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#define PV_MAX (PATH_MAX * 2)
static char g_root[PATH_MAX];
static size_t g_rootlen;

static void pv_say(const char *what, const char *detail){
    if(getenv("DISKOS_PREVIEW_QUIET")) return;
    char b[512]; int n = snprintf(b, sizeof b, "[preview] blocked %s: %s\n", what, detail ? detail : "");
    if(n > 0) (void)!write(2, b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
}

__attribute__((constructor)) static void pv_init(void){
    const char *r = getenv("DISKOS_PREVIEW_ROOT");
    if(!r || r[0] != '/' || strlen(r) >= sizeof g_root - 1){
        static const char m[] = "diskOS preview: set DISKOS_PREVIEW_ROOT to the sandbox (an absolute path); refusing to run\n";
        (void)!write(2, m, sizeof m - 1); _exit(2);
    }
    strcpy(g_root, r); g_rootlen = strlen(g_root);
    while(g_rootlen > 1 && g_root[g_rootlen - 1] == '/') g_root[--g_rootlen] = 0;
}

static int starts(const char *p, const char *pre){ return !strncmp(p, pre, strlen(pre)); }
static int pass_through(const char *p){
    if(!strncmp(p, g_root, g_rootlen) && (p[g_rootlen] == '/' || !p[g_rootlen])) return 1;   /* already inside */
    if(!strcmp(p, "/dev/null") || !strcmp(p, "/dev/zero") || !strcmp(p, "/dev/urandom") || !strcmp(p, "/dev/random"))
        return 1;
    if(!strcmp(p, "/etc/localtime") || starts(p, "/usr/share/zoneinfo/")) return 1;
    if(starts(p, "/sys/devices/system/cpu/")) return 1;
    if(starts(p, "/proc/")){
        const char *q = p + 6;
        if(starts(q, "self/mounts") || starts(q, "mounts")) return 0;     /* the sandbox says the card is mounted */
        if(starts(q, "self/") || starts(q, "thread-self/")) return 1;
        if(*q >= '0' && *q <= '9') return 1;                               /* /proc/<pid>: our children */
        if(starts(q, "meminfo") || starts(q, "stat") || starts(q, "uptime") || starts(q, "loadavg") ||
           starts(q, "sys/kernel/random/")) return 1;
        return 0;
    }
    return 0;
}
/* Async-signal-safe (used between fork and exec): no malloc, no stdio. */
static const char *pv_map(const char *p, char *buf){
    if(!p || p[0] != '/' || pass_through(p)) return p;
    size_t n = strlen(p);
    if(g_rootlen + n + 1 > PV_MAX){ return "/nonexistent-diskos-preview-path"; }
    memcpy(buf, g_root, g_rootlen); memcpy(buf + g_rootlen, p, n + 1);
    return buf;
}
/* Take the sandbox prefix off a path the kernel gave back (realpath, glob), so the UI keeps its device paths. */
static void pv_unmap(char *p){
    if(p && !strncmp(p, g_root, g_rootlen) && (p[g_rootlen] == '/' || !p[g_rootlen])){
        if(!p[g_rootlen]){ p[0] = '/'; p[1] = 0; }
        else memmove(p, p + g_rootlen, strlen(p + g_rootlen) + 1);
    }
}
#define MAP(name, p) char name##_b[PV_MAX]; const char *name = pv_map((p), name##_b)

/* ---- files ---- */
int __real_open(const char *, int, ...);
int __wrap_open(const char *p, int fl, ...){
    mode_t m = 0; if(fl & (O_CREAT | O_TMPFILE)){ va_list a; va_start(a, fl); m = va_arg(a, mode_t); va_end(a); }
    MAP(q, p); return __real_open(q, fl, m);
}
int __real_open64(const char *, int, ...);
int __wrap_open64(const char *p, int fl, ...){
    mode_t m = 0; if(fl & (O_CREAT | O_TMPFILE)){ va_list a; va_start(a, fl); m = va_arg(a, mode_t); va_end(a); }
    MAP(q, p); return __real_open64(q, fl, m);
}
int __real_openat(int, const char *, int, ...);
int __wrap_openat(int d, const char *p, int fl, ...){
    mode_t m = 0; if(fl & (O_CREAT | O_TMPFILE)){ va_list a; va_start(a, fl); m = va_arg(a, mode_t); va_end(a); }
    MAP(q, p); return __real_openat(d, q, fl, m);
}
int __real_creat(const char *, mode_t);
int __wrap_creat(const char *p, mode_t m){ MAP(q, p); return __real_creat(q, m); }
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *p, const char *m){ MAP(q, p); return __real_fopen(q, m); }
FILE *__real_fopen64(const char *, const char *);
FILE *__wrap_fopen64(const char *p, const char *m){ MAP(q, p); return __real_fopen64(q, m); }
FILE *__real_freopen(const char *, const char *, FILE *);
FILE *__wrap_freopen(const char *p, const char *m, FILE *f){ MAP(q, p); return __real_freopen(q, m, f); }

#define WRAP1(ret, fn, T1)          ret __real_##fn(const char *, T1); \
    ret __wrap_##fn(const char *p, T1 a){ MAP(q, p); return __real_##fn(q, a); }
#define WRAP0(ret, fn)              ret __real_##fn(const char *); \
    ret __wrap_##fn(const char *p){ MAP(q, p); return __real_##fn(q); }
/* the card is a mount on a Disc: /tmp/sdcard reports a device of its own (the scanner checks it is a mountpoint) */
static void pv_card_dev(const char *p, dev_t *dev){
    if(!strcmp(p, "/tmp/sdcard") || !strcmp(p, "/tmp/sdcard/")) *dev ^= 0x5D;
}
int __real_stat(const char *, struct stat *);
int __wrap_stat(const char *p, struct stat *s){ MAP(q, p); int r = __real_stat(q, s); if(!r) pv_card_dev(p, &s->st_dev); return r; }
int __real_lstat(const char *, struct stat *);
int __wrap_lstat(const char *p, struct stat *s){ MAP(q, p); int r = __real_lstat(q, s); if(!r) pv_card_dev(p, &s->st_dev); return r; }
/* SQLite is built with 64-bit file offsets: its stat calls link to the *64 names */
int __real_stat64(const char *, struct stat64 *);
int __wrap_stat64(const char *p, struct stat64 *s){ MAP(q, p); int r = __real_stat64(q, s); if(!r) pv_card_dev(p, &s->st_dev); return r; }
int __real_lstat64(const char *, struct stat64 *);
int __wrap_lstat64(const char *p, struct stat64 *s){ MAP(q, p); int r = __real_lstat64(q, s); if(!r) pv_card_dev(p, &s->st_dev); return r; }
WRAP1(int, access, int)
WRAP1(int, mkdir, mode_t)
WRAP1(int, chmod, mode_t)
WRAP1(int, truncate, off_t)
WRAP1(int, statvfs, struct statvfs *)
WRAP1(int, statfs, struct statfs *)
WRAP1(int, utime, const struct utimbuf *)
WRAP1(int, utimes, const struct timeval *)
WRAP1(int, mkfifo, mode_t)
WRAP0(int, rmdir)
WRAP0(int, unlink)
WRAP0(int, chdir)
WRAP0(DIR *, opendir)
int __real_chown(const char *, uid_t, gid_t);
int __wrap_chown(const char *p, uid_t u, gid_t g){ MAP(q, p); return __real_chown(q, u, g); }
int __real_lchown(const char *, uid_t, gid_t);
int __wrap_lchown(const char *p, uid_t u, gid_t g){ MAP(q, p); return __real_lchown(q, u, g); }
int __real_faccessat(int, const char *, int, int);
int __wrap_faccessat(int d, const char *p, int m, int f){ MAP(q, p); return __real_faccessat(d, q, m, f); }
int __real_fstatat(int, const char *, struct stat *, int);
int __wrap_fstatat(int d, const char *p, struct stat *s, int f){ MAP(q, p); return __real_fstatat(d, q, s, f); }
int __real_mkdirat(int, const char *, mode_t);
int __wrap_mkdirat(int d, const char *p, mode_t m){ MAP(q, p); return __real_mkdirat(d, q, m); }
int __real_unlinkat(int, const char *, int);
int __wrap_unlinkat(int d, const char *p, int f){ MAP(q, p); return __real_unlinkat(d, q, f); }
int __real_utimensat(int, const char *, const struct timespec *, int);
int __wrap_utimensat(int d, const char *p, const struct timespec *t, int f){ MAP(q, p); return __real_utimensat(d, q, t, f); }
int __real_rename(const char *, const char *);
int __wrap_rename(const char *a, const char *b){ MAP(x, a); MAP(y, b); return __real_rename(x, y); }
int __real_renameat(int, const char *, int, const char *);
int __wrap_renameat(int d1, const char *a, int d2, const char *b){ MAP(x, a); MAP(y, b); return __real_renameat(d1, x, d2, y); }
int __real_link(const char *, const char *);
int __wrap_link(const char *a, const char *b){ MAP(x, a); MAP(y, b); return __real_link(x, y); }
int __real_symlink(const char *, const char *);
int __wrap_symlink(const char *a, const char *b){ MAP(y, b); return __real_symlink(a, y); }   /* the target text stays */
ssize_t __real_readlink(const char *, char *, size_t);
ssize_t __wrap_readlink(const char *p, char *o, size_t n){ MAP(q, p); return __real_readlink(q, o, n); }
char *__real_realpath(const char *, char *);
char *__wrap_realpath(const char *p, char *o){ MAP(q, p); char *r = __real_realpath(q, o); pv_unmap(r); return r; }
int __real_scandir(const char *, struct dirent ***, int (*)(const struct dirent *),
                   int (*)(const struct dirent **, const struct dirent **));
int __wrap_scandir(const char *p, struct dirent ***l, int (*f)(const struct dirent *),
                   int (*c)(const struct dirent **, const struct dirent **)){ MAP(q, p); return __real_scandir(q, l, f, c); }
int __real_inotify_add_watch(int, const char *, uint32_t);
int __wrap_inotify_add_watch(int fd, const char *p, uint32_t m){ MAP(q, p); return __real_inotify_add_watch(fd, q, m); }
int __real_glob(const char *, int, int (*)(const char *, int), glob_t *);
int __wrap_glob(const char *p, int f, int (*e)(const char *, int), glob_t *g){
    MAP(q, p); int r = __real_glob(q, f, e, g);
    if(r == 0) for(size_t i = 0; i < g->gl_pathc; i++) pv_unmap(g->gl_pathv[g->gl_offs + i]);
    return r;
}
/* Temporary-file templates: run the real call on the sandbox copy, then copy the chosen name back. */
static void tmpl_back(char *t, const char *m){ size_t a = strlen(t), b = strlen(m); if(b >= a) memcpy(t, m + (b - a), a); }
int __real_mkstemp(char *);
int __wrap_mkstemp(char *t){ char b[PV_MAX]; const char *m = pv_map(t, b); if(m == t) return __real_mkstemp(t);
    int r = __real_mkstemp(b); if(r >= 0) tmpl_back(t, b); return r; }
int __real_mkstemps(char *, int);
int __wrap_mkstemps(char *t, int s){ char b[PV_MAX]; const char *m = pv_map(t, b); if(m == t) return __real_mkstemps(t, s);
    int r = __real_mkstemps(b, s); if(r >= 0) tmpl_back(t, b); return r; }
int __real_mkostemp(char *, int);
int __wrap_mkostemp(char *t, int f){ char b[PV_MAX]; const char *m = pv_map(t, b); if(m == t) return __real_mkostemp(t, f);
    int r = __real_mkostemp(b, f); if(r >= 0) tmpl_back(t, b); return r; }
char *__real_mkdtemp(char *);
char *__wrap_mkdtemp(char *t){ char b[PV_MAX]; const char *m = pv_map(t, b); if(m == t) return __real_mkdtemp(t);
    char *r = __real_mkdtemp(b); if(!r) return NULL; tmpl_back(t, b); return t; }

/* ---- programs: only files inside the sandbox can run ---- */
int __real_execv(const char *, char *const[]);
int __real_execve(const char *, char *const[], char *const[]);
int __wrap_execve(const char *p, char *const a[], char *const e[]){ MAP(q, p); return __real_execve(q, a, e); }
int __wrap_execv(const char *p, char *const a[]){ MAP(q, p); return __real_execv(q, a); }
static int exec_search(const char *f, char *const a[], char *const e[]){
    if(strchr(f, '/')) return __wrap_execve(f, a, e);
    static const char *const dirs[] = { "/bin/", "/usr/bin/", "/sbin/", "/usr/sbin/", "/opt/diskos/bin/" };
    for(unsigned i = 0; i < sizeof dirs / sizeof dirs[0]; i++){
        char b[PV_MAX]; size_t d = strlen(dirs[i]), n = strlen(f);
        if(g_rootlen + d + n + 1 > sizeof b) continue;
        memcpy(b, g_root, g_rootlen); memcpy(b + g_rootlen, dirs[i], d); memcpy(b + g_rootlen + d, f, n + 1);
        if(access(b, X_OK) == 0) return __real_execve(b, a, e);
    }
    errno = ENOENT; return -1;
}
extern char **environ;
int __wrap_execvp(const char *f, char *const a[]){ return exec_search(f, a, environ); }
int __wrap_execvpe(const char *f, char *const a[], char *const e[]){ return exec_search(f, a, e); }
#define ARGS_FROM_VA(first, arr) char *arr[64]; { va_list v; va_start(v, first); int i = 0; arr[i++] = (char *)first; \
    while(i < 63 && (arr[i] = va_arg(v, char *)) != NULL) i++; arr[i] = NULL; va_end(v); }
int __wrap_execl(const char *p, const char *a0, ...){ ARGS_FROM_VA(a0, av); return __wrap_execv(p, av); }
int __wrap_execlp(const char *f, const char *a0, ...){ ARGS_FROM_VA(a0, av); return __wrap_execvp(f, av); }
int __real_posix_spawn(pid_t *, const char *, const posix_spawn_file_actions_t *, const posix_spawnattr_t *,
                       char *const[], char *const[]);
int __wrap_posix_spawn(pid_t *pid, const char *p, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at,
                       char *const a[], char *const e[]){ MAP(q, p); return __real_posix_spawn(pid, q, fa, at, a, e); }
int __wrap_posix_spawnp(pid_t *pid, const char *f, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at,
                        char *const a[], char *const e[]){
    (void)pid; (void)fa; (void)at; (void)a; (void)e; pv_say("posix_spawnp", f); return ENOENT;
}
int __wrap_system(const char *c){ if(!c) return 0; pv_say("system", c); return 127 << 8; }
FILE *__wrap_popen(const char *c, const char *m){ (void)m; pv_say("popen", c); errno = ENOENT; return NULL; }
int __real_pclose(FILE *);
int __wrap_pclose(FILE *f){ return f ? __real_pclose(f) : -1; }

/* ---- signals: this process and its own children only ---- */
static int our_child(pid_t pid){
    char path[64], buf[512]; snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
    FILE *f = __real_fopen(path, "r"); if(!f) return 0;
    size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
    char *r = strrchr(buf, ')'); if(!r) return 0;
    char st; int ppid = 0; if(sscanf(r + 1, " %c %d", &st, &ppid) != 2) return 0;
    return ppid == (int)getpid();
}
int __real_kill(pid_t, int);
int __wrap_kill(pid_t pid, int sig){
    if(pid == getpid() || (pid > 0 && sig == 0) || (pid > 0 && our_child(pid)) || (pid < -1 && our_child(-pid)))
        return __real_kill(pid, sig);
    char d[48]; snprintf(d, sizeof d, "pid %d signal %d", (int)pid, sig); pv_say("kill", d);
    errno = EPERM; return -1;
}
int __wrap_killpg(pid_t g, int sig){ return __wrap_kill(-g, sig); }

/* ---- the rest of the machine: refused ---- */
/* DISKOS_PREVIEW_NET=1: TCP sockets, connected only to this PC's loopback (the Cadence mock or a local Cadence server
 * for the Cadence app); every other address is refused at connect(). Without it, no socket at all. */
int __real_socket(int, int, int);
int __real_connect(int, const struct sockaddr *, socklen_t);
static int pv_net(void){ const char *v = getenv("DISKOS_PREVIEW_NET"); return v && v[0] == '1'; }
int __wrap_socket(int d, int t, int p){
    if(pv_net() && (d == AF_INET || d == AF_INET6) && (t & 0xf) == SOCK_STREAM) return __real_socket(d, t, p);
    char s[16]; snprintf(s, sizeof s, "domain %d", d);
    pv_say("socket", s); errno = EACCES; return -1; }
int __wrap_connect(int fd, const struct sockaddr *a, socklen_t l){
    int ok = 0;
    if(a && a->sa_family == AF_INET && l >= (socklen_t)sizeof(struct sockaddr_in))
        ok = (ntohl(((const struct sockaddr_in *)a)->sin_addr.s_addr) >> 24) == 127;
    else if(a && a->sa_family == AF_INET6 && l >= (socklen_t)sizeof(struct sockaddr_in6))
        ok = IN6_IS_ADDR_LOOPBACK(&((const struct sockaddr_in6 *)a)->sin6_addr);
    if(ok) return __real_connect(fd, a, l);
    pv_say("connect", "not loopback"); errno = ENETUNREACH; return -1;
}
int __wrap_reboot(int c){ (void)c; pv_say("reboot", ""); errno = EPERM; return -1; }
int __wrap_mount(const char *s, const char *t, const char *f, unsigned long fl, const void *d){
    (void)s; (void)f; (void)fl; (void)d; pv_say("mount", t); errno = EPERM; return -1; }
int __wrap_umount(const char *t){ pv_say("umount", t); errno = EPERM; return -1; }
int __wrap_umount2(const char *t, int f){ (void)f; pv_say("umount", t); errno = EPERM; return -1; }
int __wrap_settimeofday(const struct timeval *t, const void *z){ (void)t; (void)z; pv_say("settimeofday", ""); errno = EPERM; return -1; }
int __wrap_clock_settime(clockid_t c, const struct timespec *t){ (void)c; (void)t; pv_say("clock_settime", ""); errno = EPERM; return -1; }
int __wrap_sethostname(const char *n, size_t l){ (void)l; pv_say("sethostname", n); errno = EPERM; return -1; }

/* ---- message queues: a private name per preview process ---- */
static void mq_name(const char *n, char *o, size_t cap){
    snprintf(o, cap, "/diskos-preview.%d.%s", (int)getpid(), n && n[0] == '/' ? n + 1 : (n ? n : ""));
}
mqd_t __real_mq_open(const char *, int, ...);
mqd_t __wrap_mq_open(const char *n, int fl, ...){
    char b[NAME_MAX]; mq_name(n, b, sizeof b);
    if(fl & O_CREAT){ va_list a; va_start(a, fl); mode_t m = va_arg(a, mode_t); struct mq_attr *at = va_arg(a, struct mq_attr *);
        va_end(a); return __real_mq_open(b, fl, m, at); }
    return __real_mq_open(b, fl);
}
int __real_mq_unlink(const char *);
int __wrap_mq_unlink(const char *n){ char b[NAME_MAX]; mq_name(n, b, sizeof b); return __real_mq_unlink(b); }
void preview_mq_cleanup(void){ __wrap_mq_unlink("/ui"); __wrap_mq_unlink("/player"); }

#ifndef DISKOS_PREVIEW_HELPER
#include "lvgl/lvgl.h"
lv_indev_t *preview_pointer_indev(void);   /* display.c */
lv_indev_t *__wrap_lv_evdev_create(lv_indev_type_t type, const char *dev){
    (void)dev; return type == LV_INDEV_TYPE_POINTER ? preview_pointer_indev() : NULL;
}
#endif
