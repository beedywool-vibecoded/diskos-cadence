/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Host preview only: the sandbox's /bin/sh. It never runs anything: it logs the command and answers "done" for the
 * few boot checks that only read stock state the sandbox does not have (the player's sysconfig.db), so the UI does
 * not hold its SD features as it would on a Disc whose checks failed. Every other command fails as "not found". */
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv){
    const char *cmd = argc > 2 && !strcmp(argv[1], "-c") ? argv[2] : "";
    int ok = strstr(cmd, "/usr/data/fiio/db/sysconfig.db") != NULL;
    fprintf(stderr, "[preview] sh %s: %.160s\n", ok ? "answered" : "refused", cmd);
    return ok ? 0 : 127;
}
