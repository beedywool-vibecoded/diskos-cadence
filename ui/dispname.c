/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
#include "dispname.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *const EXT[] = {
    ".mp3", ".flac", ".ogg", ".oga", ".opus", ".m4a", ".m4b", ".mp4", ".aac", ".wav", ".wave", ".ape", ".aif", ".aiff",
    ".aifc", ".dsf", ".dff", ".dts", ".wma", ".wv", ".alac", ".mka", ".webm", ".mpc", ".tta", ".ac3", ".amr", ".mp2",
    ".m3u", ".m3u8", ".pls", ".cue",
    NULL
};
const char *dn_audio_ext(const char *name){
    if(!name) return NULL;
    const char *dot = strrchr(name, '.');
    if(!dot || dot == name || strchr(dot, '/')) return NULL;
    for(int i = 0; EXT[i]; i++) if(!strcasecmp(dot, EXT[i])) return dot;
    return NULL;
}
int dn_strip_audio_ext(char *s){
    char *e = (char *)dn_audio_ext(s);
    if(!e) return 0;
    while(e > s && e[-1] == ' ') e--;
    if(e == s) return 0;                               /* nothing would be left: keep it */
    *e = 0;
    return 1;
}
void dn_copy(char *out, size_t cap, const char *in){
    if(!cap) return;
    if(out != in) snprintf(out, cap, "%s", in ? in : "");
    dn_strip_audio_ext(out);
}
