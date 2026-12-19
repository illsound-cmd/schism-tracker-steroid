/*
 * Schism Tracker - a cross-platform Impulse Tracker clone
 * copyright (c) 2003-2005 Storlek <storlek@rigelseven.com>
 * copyright (c) 2005-2008 Mrs. Brisby <mrs.brisby@nimh.org>
 * copyright (c) 2009 Storlek & Mrs. Brisby
 * copyright (c) 2010-2012 Storlek
 * URL: http://schismtracker.org/
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#ifndef SCHISM_STEROID_H_
#define SCHISM_STEROID_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

struct song;
struct song_sample;
struct disko;
struct slurp;

/* Manual bypass bitmask per DSP module */
#define STEROID_BYPASS_EQ    (1u << 0)
#define STEROID_BYPASS_DB    (1u << 1)
#define STEROID_BYPASS_PITCH (1u << 2)
#define STEROID_BYPASS_ECHO  (1u << 3)
#define STEROID_BYPASS_REV   (1u << 4)

/* Echo multi-tap enable bitmask */
#define STEROID_TAP_A        (1u << 0)
#define STEROID_TAP_B        (1u << 1)
#define STEROID_TAP_C        (1u << 2)
#define STEROID_TAP_D        (1u << 3)

/* Variable-Mu compressor time constant modes (F/M/S) */
enum {
	STEROID_DB_FAST = 0,
	STEROID_DB_MED  = 1, /* Medium / Auto */
	STEROID_DB_SLOW = 2,
};

typedef struct steroid_sample_fx {
	uint16_t bypass_flags;       /* manual bypass bitmask */
	uint8_t  echo_taps;          /* bit0..3 = A, B, C, D (default STEROID_TAP_A) */
	uint8_t  db_fms_mode;        /* 0=Fast, 1=Med/Auto, 2=Slow (default 1) */

	/* Pitch Shift (Rubber Band R3, per-sample) */
	int16_t  pitch_semitones;    /* -24..+24, default 0 */
	int16_t  pitch_cents;        /* -100..+100, default 0 */
	float    pitch_target_sec;   /* 0.0f = neutral/unchanged, else [0.02..60.0] */
	bool     pitch_keep_formant; /* default false */
	bool     pitch_wrap_loop;    /* default false */

	/* EQ (3-Band) */
	float    eq_low_db;          /* -12.0..+12.0, default 0.0 */
	float    eq_mid_db;          /* -12.0..+12.0, default 0.0 */
	float    eq_hi_db;           /* -12.0..+12.0, default 0.0 */

	/* DB (Variable-Mu Compressor, MJUC jr. style) */
	float    db_comp;            /* 0.0..100.0 %, default 0.0 */
	float    db_make_db;         /* -12.0..+24.0 dB, default 0.0 */

	/* ECHO (Valhalla Delay style) */
	float    echo_mix;           /* 0.0..100.0 %, default 0.0 */
	float    echo_delay_ms;      /* 10.0..1500.0 ms, default 300.0 */
	float    echo_fbk;           /* 0.0..95.0 %, default 40.0 */
	float    echo_spread;        /* 0.0..100.0 %, default 25.0 */
	float    echo_drive;         /* 0.0..100.0 %, default 0.0 */
	float    echo_mod;           /* 0.0..100.0 %, default 15.0 */
	float    echo_diff;          /* 0.0..100.0 %, default 0.0 */
	float    echo_eq;            /* 0.0..100.0 (50.0 neutral), default 50.0 */

	/* REV (Valhalla Reverb style) */
	float    rev_mix;            /* 0.0..100.0 %, default 0.0 */
	float    rev_predelay_ms;    /* 0.0..200.0 ms, default 20.0 */
	float    rev_decay_sec;      /* 0.2..12.0 s, default 2.5 */
	float    rev_damp;           /* 0.0..100.0 %, default 35.0 */
	float    rev_shape;          /* 0.0..100.0 %, default 50.0 */
	float    rev_diff;           /* 0.0..100.0 %, default 70.0 */
	float    rev_mod;            /* 0.0..100.0 %, default 25.0 */
	float    rev_eq;             /* 0.0..100.0 (50.0 neutral), default 50.0 */

	uint32_t revision;           /* bumped on edit for cache invalidation */
} steroid_sample_fx_t;

void steroid_fx_init_defaults(steroid_sample_fx_t *fx);
void steroid_fx_clamp(steroid_sample_fx_t *fx);
double steroid_sample_orig_duration_sec(const struct song_sample *smp);

bool steroid_fx_is_default(const steroid_sample_fx_t *fx);
bool steroid_fx_pitch_active(const struct song_sample *smp);
bool steroid_fx_eq_active(const steroid_sample_fx_t *fx);
bool steroid_fx_db_active(const steroid_sample_fx_t *fx);
bool steroid_fx_echo_active(const steroid_sample_fx_t *fx);
bool steroid_fx_rev_active(const steroid_sample_fx_t *fx);
bool steroid_fx_any_realtime_active(const steroid_sample_fx_t *fx);

/* Backward-compatible trailing STFX chunk inside .it files */
int steroid_it_write_chunk(struct disko *fp, const struct song *song, uint32_t nsmp);
int steroid_it_read_chunk(struct slurp *fp, struct song *song);

#endif /* SCHISM_STEROID_H_ */
