/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Host harness for the UI side of over-the-air updates (ota.c): the release lookup and the download + verify + stage,
 * exactly as the Disc runs them, against a server given on the command line (a local fake of the GitHub API,
 * tests/test_ota_fork.py) and a sandbox that stands in for /etc/diskos-ota and /usr/data/updates.
 *
 *   ota_stage_test fetch <sandbox> <latest_url> <dl_base>                 -> "tag=<tag> bundle=<0|1>" or "fetch=-1"
 *   ota_stage_test stage <sandbox> <latest_url> <dl_base> <running> <tag> -> "rc=<OTA_*> version=<v>" (+ pending check)
 *
 * <sandbox> holds etc/diskos-ota/{root.pub.pem,epochs,diskos-verify.sh} and data/ (data/updates is created). */
#include "../ota.h"
#include "../system.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *rc_name(int rc){
    static const char *n[] = { "OK", "CANCEL", "NET", "SPACE", "UNSUPPORTED", "SIG", "OLDER", "BAD", "IO", "OFF", "REJECTED" };
    return rc >= 0 && rc < (int)(sizeof n / sizeof n[0]) ? n[rc] : "?";
}

int main(int argc, char **argv){
    if(argc < 5){ fprintf(stderr, "usage: see the header\n"); return 2; }
    char upd[512], data[512], rootpub[512], epochs[512], verifier[512], oper[512];
    snprintf(upd, sizeof upd, "%s/data/updates", argv[2]);
    snprintf(data, sizeof data, "%s/data", argv[2]);
    snprintf(rootpub, sizeof rootpub, "%s/etc/diskos-ota/root.pub.pem", argv[2]);
    snprintf(epochs, sizeof epochs, "%s/etc/diskos-ota/epochs", argv[2]);
    snprintf(verifier, sizeof verifier, "%s/etc/diskos-ota/diskos-verify.sh", argv[2]);
    snprintf(oper, sizeof oper, "%s/operstate", argv[2]);
    ota_paths_t p = { upd, rootpub, epochs, verifier, argv[3], argv[4], data, oper,
                      "/nonexistent/run", "/nonexistent/launched", "/nonexistent/pcm*", "/proc/self/exe" };
    if(!strcmp(argv[1], "fetch")){
        char tag[40] = ""; int bundle = 0;
        if(ota_fetch_release(&p, tag, sizeof tag, &bundle) != 0){ printf("fetch=-1\n"); return 0; }
        printf("tag=%s bundle=%d\n", tag, bundle);
        return 0;
    }
    if(!strcmp(argv[1], "stage") && argc >= 7){
        ota_prog_t pg; memset(&pg, 0, sizeof pg);
        int rc = ota_stage(&p, argv[5], argv[6], &pg);
        char ver[40] = "";
        int pending = ota_pending(&p, ver, sizeof ver);
        printf("rc=%s version=%s pending=%d pending_version=%s\n", rc_name(rc), pg.version, pending, ver);
        return 0;
    }
    fprintf(stderr, "unknown mode\n");
    return 2;
}
