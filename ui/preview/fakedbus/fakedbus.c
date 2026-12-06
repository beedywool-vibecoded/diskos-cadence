/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* The preview's stand-in for dbus-send / dbus-monitor (the Bluetooth DAC's "Phone audio" run, README.md): installed
 * under both names, it prints $FAKEDBUS_DIR/<name>.txt (objs.txt for GetManagedObjects, getall.txt for GetAll,
 * monitor.txt for dbus-monitor); a "#sleep N" line pauses N ms; the monitor then stays. Method calls (Play, Pause,
 * Next...) are only appended to $FAKEDBUS_DIR/calls.log. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
int main(int argc, char **argv){
    const char *b = strrchr(argv[0], '/'); b = b ? b + 1 : argv[0];
    int mon = !strcmp(b, "dbus-monitor");
    const char *dir = getenv("FAKEDBUS_DIR"); if(!dir) dir = ".";
    char f[512], lgp[512];
    snprintf(lgp, sizeof lgp, "%s/calls.log", dir);
    if(mon) snprintf(f, sizeof f, "%s/monitor.txt", dir);
    else {
        int getall = 0, call = 0;
        for(int i = 1; i < argc; i++){ if(strstr(argv[i], "GetAll")) getall = 1; if(strstr(argv[i], "method_call")) call = 1; }
        FILE *lg = fopen(lgp, "a"); if(lg){ for(int i = 1; i < argc; i++) fprintf(lg, "%s ", argv[i]); fputc('\n', lg); fclose(lg); }
        if(call) return 0;
        snprintf(f, sizeof f, "%s/%s.txt", dir, getall ? "getall" : "objs");
    }
    FILE *in = fopen(f, "r");
    char line[1024];
    while(in && fgets(line, sizeof line, in)){
        if(!strncmp(line, "#sleep ", 7)){ fflush(stdout); usleep(atoi(line + 7) * 1000); continue; }
        fputs(line, stdout);
    }
    fflush(stdout);
    if(mon) for(;;) pause();
    return 0;
}
