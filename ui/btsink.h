/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKOS_BTSINK_H
#define DISKOS_BTSINK_H
/* Bluetooth DAC mode: the phone's song on Now Playing and the Disc's controls driving the phone (btsink.c). */
void btsink_init(void);   /* once, at start: registers the playback facade's PB_SRC_BTSINK command sink */
void btsink_tick(void);   /* UI thread, every 250 ms: on only while the source is the Bluetooth receiver */
int  btsink_active(void);
int  btsink_phone_audio(void);   /* 1 = "Phone audio": the stream flows but the player's song is not what is heard (no skip, no progress) */
#endif
