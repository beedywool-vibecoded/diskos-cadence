/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* The preview's stand-in for dbus-send / dbus-monitor (the Bluetooth DAC's "Phone audio" run, README.md): installed
 * under both names, it prints $FAKEDBUS_DIR/<name>.txt (objs.txt for GetManagedObjects, getall.txt for GetAll,
 * monitor.txt for dbus-monitor); a "#sleep N" line pauses N ms; the monitor then stays. Method calls (Play, Pause,
 * Next...) are only appended to $FAKEDBUS_DIR/calls.log. The UI polls GetManagedObjects every second (1.0.5), so the
 * reply follows the phone's story like BlueZ's would: from 11 s after the monitor started (its "playing" signal) the
 * player says playing and its Position runs on from 83000 ms ($FAKEDBUS_DIR/t0 holds the monitor's start). */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>
static long long ms_now(void){ struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
int main(int argc, char **argv){
    const char *b = strrchr(argv[0], '/'); b = b ? b + 1 : argv[0];
    int mon = !strcmp(b, "dbus-monitor");
    const char *dir = getenv("FAKEDBUS_DIR"); if(!dir) dir = ".";
    char f[512], lgp[512];
    snprintf(lgp, sizeof lgp, "%s/calls.log", dir);
    char t0p[512]; snprintf(t0p, sizeof t0p, "%s/t0", dir);
    long long since = -1;
    if(mon){
        snprintf(f, sizeof f, "%s/monitor.txt", dir);
        FILE *t = fopen(t0p, "w"); if(t){ fprintf(t, "%lld\n", ms_now()); fclose(t); }
    }
    else {
        int getall = 0, call = 0;
        for(int i = 1; i < argc; i++){ if(strstr(argv[i], "GetAll")) getall = 1; if(strstr(argv[i], "method_call")) call = 1; }
        FILE *lg = fopen(lgp, "a"); if(lg){ for(int i = 1; i < argc; i++) fprintf(lg, "%s ", argv[i]); fputc('\n', lg); fclose(lg); }
        if(call) return 0;
        snprintf(f, sizeof f, "%s/%s.txt", dir, getall ? "getall" : "objs");
        FILE *t = getall ? NULL : fopen(t0p, "r");
        long long t0 = 0;
        if(t){ if(fscanf(t, "%lld", &t0) == 1) since = ms_now() - t0; fclose(t); }
    }
    FILE *in = fopen(f, "r");
    char line[1024];
    while(in && fgets(line, sizeof line, in)){
        if(!strncmp(line, "#sleep ", 7)){ fflush(stdout); usleep(atoi(line + 7) * 1000); continue; }
        if(since >= 11000 && strstr(line, "string \"paused\"")){ fputs("                     variant                         string \"playing\"\n", stdout); continue; }
        if(since >= 11000 && strstr(line, "uint32 83000")){ printf("                     variant                         uint32 %lld\n", 83000 + since - 11000); continue; }
        fputs(line, stdout);
    }
    fflush(stdout);
    if(mon) for(;;) pause();
    return 0;
}
