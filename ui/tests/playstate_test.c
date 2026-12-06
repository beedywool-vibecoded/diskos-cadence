/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 diskOS contributors */
/* Off-device host test for playstate.c (pure play/pause inference). No globals -> no fork isolation
 * needed; each case uses its own playstate_t. Built under ASan/UBSan via tests/Makefile. */
#include <stdio.h>
#include "playstate.h"
#include <string.h>

static int fails = 0;
#define CHECK(c,m) do{ if(!(c)){ printf("  FAIL: %s\n", m); fails++; } }while(0)

int main(void){
    /* 1. a PAUSED track (position constant): reads playing within the grace window on first sight, then
     *    self-corrects to paused once it never advances (matches the original heuristic; a false-paused
     *    at startup would break autorouting - see the reducer's first-observation note). */
    { playstate_t ps = {-1,0}; unsigned t = 100000;
      CHECK(playstate_playing(&ps,1,60000,t,      1600,0)==1, "first obs within grace -> playing");
      CHECK(playstate_playing(&ps,1,60000,t+1000, 1600,0)==1, "still within grace -> playing");
      CHECK(playstate_playing(&ps,1,60000,t+1700, 1600,0)==0, "no advance past grace -> paused"); }

    /* 2. an advancing position reads as playing (from the 2nd sample on) */
    { playstate_t ps = {-1,0}; unsigned t = 0;
      playstate_playing(&ps,1,1000,t,1600,0);                                  /* first obs -> 0 */
      CHECK(playstate_playing(&ps,1,2000,t+1000,1600,0)==1, "advance -> playing");
      CHECK(playstate_playing(&ps,1,3000,t+2000,1600,0)==1, "keeps playing"); }

    /* 3. playback that stalls (position stops advancing) flips to paused after the grace window */
    { playstate_t ps = {-1,0}; unsigned t = 0;
      playstate_playing(&ps,1,1000,t,1600,0);
      playstate_playing(&ps,1,2000,t+1000,1600,0);                              /* playing, change@t+1000 */
      CHECK(playstate_playing(&ps,1,2000,t+1500,1600,0)==1, "within grace still playing");
      CHECK(playstate_playing(&ps,1,2000,t+3000,1600,0)==0, "stalled past grace -> paused"); }

    /* 4. a backward/rewind jump does NOT count as advancing (original code wrongly did) */
    { playstate_t ps = {-1,0}; unsigned t = 0;
      playstate_playing(&ps,1,5000,t,1600,0);
      playstate_playing(&ps,1,6000,t+1000,1600,0);                              /* playing */
      CHECK(playstate_playing(&ps,1,6000,t+3000,1600,0)==0, "paused after grace");
      CHECK(playstate_playing(&ps,1,1000,t+3100,1600,0)==0, "backward jump not advancing"); }

    /* 5. no track -> not playing, and the observation resets */
    { playstate_t ps = {-1,0};
      playstate_playing(&ps,1,1000,0,1600,0);
      CHECK(playstate_playing(&ps,0,0,1000,1600,0)==0, "no track -> paused");
      CHECK(ps.last_pos_ms == -1, "no track resets observation"); }

    /* 6. with the upper bound set, a large forward PAUSED seek is not playback; a small advance is */
    { playstate_t ps = {-1,0}; unsigned t = 0, bound = 1500;
      playstate_playing(&ps,1,60000,t,1600,bound);
      playstate_playing(&ps,1,60000,t+3000,1600,bound);                         /* paused (stale) */
      CHECK(playstate_playing(&ps,1,63000,t+3100,1600,bound)==0, "+3s paused seek not playing (bounded)");
      playstate_playing(&ps,1,63000,t+3200,1600,bound);
      CHECK(playstate_playing(&ps,1,64000,t+4200,1600,bound)==1, "normal +1s advance -> playing (bounded)"); }

    /* 7. monotonic tick wraparound near UINT_MAX is handled (unsigned subtraction) */
    { playstate_t ps = {-1,0}; unsigned t = 0xFFFFFC00u;
      playstate_playing(&ps,1,1000,t,1600,0);
      CHECK(playstate_playing(&ps,1,2000,t+500,1600,0)==1, "advance across near-wrap -> playing");
      CHECK(playstate_playing(&ps,1,2000,(unsigned)(t+500+2000),1600,0)==0, "stall across wrap -> paused"); }


    /* ===== what the play key shows (pptruth): the Disc's own key, taps, the player's a2 reports ===== */
    /* 8. the Disc's key pauses with Cover only up (owner report 1.0.1): the position frames stop, the inference still says
     *    playing for its 1.6 s grace; the key's prediction shows paused at once and never flips back to playing */
    { pptruth_t t; ppt_init(&t); unsigned T = 50000;
      CHECK(ppt_effective(&t,1,T-10,0,0,-1)==1, "before the key: playing");
      ppt_toggle(&t,1,T,7);
      CHECK(ppt_effective(&t,1,T+1,1,7,0)==0, "key press: paused at once (stale report unchanged)");
      CHECK(ppt_effective(&t,1,T+1500,1,7,0)==0, "inference lags (still 1): paused");
      CHECK(ppt_effective(&t,0,T+1700,1,7,0)==0, "inference agrees: paused");
      CHECK(ppt_effective(&t,0,T+2300,1,7,0)==0, "after the hint: paused (no flip back)");
      CHECK(ppt_effective(&t,0,T+9000,1,7,0)==0, "much later: paused"); }

    /* 9. the player reports the pause (a2 state 1) 60 ms after the key: confirmed and held while the inference lags,
     *    even past the hint's 2.2 s; then the inference takes over */
    { pptruth_t t; ppt_init(&t); unsigned T = 1000;
      ppt_toggle(&t,1,T,3);
      CHECK(ppt_effective(&t,1,T+60,1,4,1)==0, "report paused: paused");
      CHECK(ppt_effective(&t,1,T+2400,1,4,1)==0, "inference still 1 at 2.4 s: the report holds");
      CHECK(ppt_effective(&t,1,T+60+2500,1,4,1)==1, "the report's hold ends after 2.5 s"); }

    /* 10. a key press the player ignored: its report 400 ms later says playing -> playing again */
    { pptruth_t t; ppt_init(&t); unsigned T = 1000;
      ppt_toggle(&t,1,T,3);
      CHECK(ppt_effective(&t,1,T+100,1,3,0)==0, "predicted paused");
      CHECK(ppt_effective(&t,1,T+400,1,4,0)==1, "the player says it plays: playing"); }

    /* 11. a report sent before the player acted (arrives 20 ms after the key, says playing) is not a contradiction; the
     *     answer to the probe (newer) says paused */
    { pptruth_t t; ppt_init(&t); unsigned T = 1000;
      ppt_toggle(&t,1,T,3);
      CHECK(ppt_effective(&t,1,T+20,1,4,0)==0, "early stale report ignored");
      CHECK(ppt_effective(&t,1,T+350,1,4,0)==0, "the same stale report later: still ignored");
      CHECK(ppt_effective(&t,1,T+380,1,5,1)==0, "the probe's answer: paused"); }

    /* 12. the log's sequence: pause by the key, then a second press 0.9 s later (resume): playing at once */
    { pptruth_t t; ppt_init(&t); unsigned T = 1000;
      ppt_toggle(&t,1,T,3);
      int shown = ppt_effective(&t,1,T+900,0,0,-1);
      CHECK(shown==0, "paused after the first press");
      ppt_toggle(&t,shown,T+900,3);
      CHECK(ppt_effective(&t,1,T+901,0,0,-1)==1, "second press: playing");
      CHECK(ppt_effective(&t,1,T+5000,0,0,-1)==1, "and the inference agrees later"); }

    /* 13. resume by the key from paused: playing at once, the inference follows on the first advancing frames */
    { pptruth_t t; ppt_init(&t); unsigned T = 1000;
      ppt_toggle(&t,0,T,3);
      CHECK(ppt_effective(&t,0,T+100,0,0,-1)==1, "resume predicted");
      CHECK(ppt_effective(&t,1,T+600,0,0,-1)==1, "inference playing"); }

    /* 14. a remote source (no valid local report): the prediction alone, then whatever the source says */
    { pptruth_t t; ppt_init(&t); unsigned T = 1000;
      ppt_toggle(&t,1,T,3);
      CHECK(ppt_effective(&t,1,T+100,0,9,1)==0, "invalid report ignored: prediction");
      CHECK(ppt_effective(&t,1,T+2300,0,9,1)==1, "after the hint: the source's state"); }

    /* ===== the loader's timing (kit: 300 ms delay, 500 ms minimum) ===== */
    { loadvis_t v = {0}; unsigned T = 10000;
      CHECK(loadvis_step(&v,1,T)==0, "fast: not at once");
      CHECK(loadvis_step(&v,1,T+250)==0, "fast: not at 250 ms");
      CHECK(loadvis_step(&v,0,T+280)==0, "fast start (280 ms): never shown");
      CHECK(loadvis_step(&v,0,T+2000)==0, "still hidden"); }
    { loadvis_t v = {0}; unsigned T = 10000;
      loadvis_step(&v,1,T);
      CHECK(loadvis_step(&v,1,T+300)==1, "slow: shown at 300 ms");
      CHECK(loadvis_step(&v,0,T+400)==1, "ends at 400 ms: kept (shown 100 ms)");
      CHECK(loadvis_step(&v,0,T+799)==1, "kept until 500 ms shown");
      CHECK(loadvis_step(&v,0,T+800)==0, "gone after 500 ms"); }
    { loadvis_t v = {0}; unsigned T = 10000;
      loadvis_step(&v,1,T); loadvis_step(&v,1,T+300);
      CHECK(loadvis_step(&v,1,T+2500)==1, "long load: shown");
      CHECK(loadvis_step(&v,0,T+2600)==0, "gone as soon as it ends (shown > 500 ms)"); }

    /* ===== first audio after a play request ===== */
    /* 15. a Library tap while another song plays: its frames keep advancing (not ours), the new track comes, then audio */
    { firstaudio_t f; fa_obs o = {1, 5, 60000, 40};
      fa_begin(&f,&o,1);
      o.pos_ms = 60500; o.pos_seq = 41; CHECK(fa_step(&f,&o)==0, "old song advancing: not ours");
      o.token = 6; o.pos_ms = 0; o.pos_seq = 0; CHECK(fa_step(&f,&o)==0, "new track, position 0: not yet");
      o.pos_seq = 0; CHECK(fa_step(&f,&o)==0, "no fresh frame: not yet");
      o.pos_ms = 480; o.pos_seq = 50; CHECK(fa_step(&f,&o)==1, "first advancing frame: first audio");
      o.pos_ms = 980; o.pos_seq = 51; CHECK(fa_step(&f,&o)==0, "only once"); }
    { firstaudio_t f; fa_obs o = {1, 5, 60000, 40};                     /* the song report, once */
      fa_begin(&f,&o,1);
      CHECK(f.song_new==0, "nothing reported yet");
      o.pos_ms = 60500; o.pos_seq = 41; fa_step(&f,&o); CHECK(f.song_new==0, "old song: no report");
      o.token = 6; o.pos_ms = 0; o.pos_seq = 0; fa_step(&f,&o); CHECK(f.song_new==1, "new token: the song is reported");
      f.song_new = 0; o.token = 7; fa_step(&f,&o); CHECK(f.song_new==0, "a second change is not a new report"); }
    { char b[200]; play_split_t s = { 95, 2300, 2310, 2420, 0 };
      play_split_line(b, sizeof b, "Library", &s);
      if(strcmp(b, "play: split (Library): tap 0, sent 95 ms, song reported 2300 ms (+2205), cover asked 2310 ms, first audio 2420 ms (+120)")){ puts(b); CHECK(0, "split line, Library"); }
      play_split_t p = { 1210, 0, 0, 3320, 1 };
      play_split_line(b, sizeof b, "next", &p);
      if(strcmp(b, "play: split (next): tap 0, sent 1210 ms (after 0666/0657), song report not seen, first audio 3320 ms (+2110)")){ puts(b); CHECK(0, "split line, next"); }
      play_split_t q = { 80, 400, 0, 0, 0 };
      CHECK(play_split_line(b, 20, NULL, &q) == 19 && strlen(b) == 19, "cut to the buffer"); }
    /* 16. the same song tapped again (same identity): it starts over, then advances */
    { firstaudio_t f; fa_obs o = {1, 5, 90000, 40};
      fa_begin(&f,&o,1);
      o.pos_ms = 90500; o.pos_seq = 41; CHECK(fa_step(&f,&o)==0, "still the old position");
      o.pos_ms = 0; o.pos_seq = 42; CHECK(fa_step(&f,&o)==0, "back to 0");
      o.pos_ms = 500; o.pos_seq = 43; CHECK(fa_step(&f,&o)==1, "advancing from the start: audio"); }
    /* 17. nothing was playing (paused song, a stall): the first advancing frame is the audio */
    { firstaudio_t f; fa_obs o = {1, 5, 59000, 40};
      fa_begin(&f,&o,0);
      o.pos_ms = 59000; o.pos_seq = 41; CHECK(fa_step(&f,&o)==0, "a frame at the same place");
      o.pos_ms = 59500; o.pos_seq = 42; CHECK(fa_step(&f,&o)==1, "it moves: audio"); }
    /* 18. a Cadence song that starts at a remembered position: 0, the seek, then advancing */
    { firstaudio_t f; fa_obs o = {0, 5, 0, 0};
      fa_begin(&f,&o,0);
      o.have_track = 1; o.token = 6; o.pos_ms = 0; o.pos_seq = 3; CHECK(fa_step(&f,&o)==0, "position 0");
      o.pos_ms = 102000; o.pos_seq = 4; CHECK(fa_step(&f,&o)==0, "the seek is not audio");
      o.pos_ms = 102500; o.pos_seq = 5; CHECK(fa_step(&f,&o)==1, "advancing after the seek: audio"); }
    /* 19. the old song's last frame jumping forward is not audio of the new one */
    { firstaudio_t f; fa_obs o = {1, 5, 1000, 40};
      fa_begin(&f,&o,1);
      o.token = 6; o.pos_ms = 0; o.pos_seq = 0; fa_step(&f,&o);
      o.pos_ms = 95000; o.pos_seq = 41; CHECK(fa_step(&f,&o)==0, "a 95 s jump is not audio"); }
    printf("%s (%d failure%s)\n", fails ? "FAIL" : "PASS", fails, fails==1?"":"s");
    return fails ? 1 : 0;
}
