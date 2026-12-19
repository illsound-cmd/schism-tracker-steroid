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

#ifndef SCHISM_STEROID_DSP_H_
#define SCHISM_STEROID_DSP_H_

#include "steroid.h"

#define STRETCH_GUARD_FRAMES 16

typedef struct stretch_buffer {
	int16_t *pcm_alloc;
	int16_t *pcm_data;    /* points to pcm_alloc + STRETCH_GUARD_FRAMES * channels */
	uint32_t length;      /* usable frame count */
	uint32_t channels;    /* 1 or 2 */
	uint32_t sample_rate; /* source C5 sample rate (e.g., smp->c5speed) */
	uint64_t cache_hash;
	int32_t  refcount;
} stretch_buffer_t;

struct steroid_dsp_pool;

/* Pitch Shift (Rubber Band R3) background worker & cache */
void stretch_engine_init(void);
void stretch_engine_quit(void);
void stretch_engine_clear_cache(void);
void stretch_engine_wait_idle(void);

stretch_buffer_t *stretch_buf_ref(stretch_buffer_t *buf);
void stretch_buf_unref(stretch_buffer_t *buf);

void steroid_pitch_request(const struct song *csf, uint32_t sample_id);
stretch_buffer_t *steroid_pitch_lookup(const struct song *csf, uint32_t sample_id);
stretch_buffer_t *steroid_pitch_render_sync(const struct song *csf, uint32_t sample_id);
void steroid_pitch_prewarm_song(const struct song *csf);

/* Real-time per-sample stereo DSP bus pool (EQ -> DB -> Echo -> Reverb) */
struct steroid_dsp_pool *steroid_dsp_pool_create(void);
void steroid_dsp_pool_destroy(struct steroid_dsp_pool *pool);
void steroid_dsp_pool_reset(struct steroid_dsp_pool *pool);
void steroid_dsp_pool_reset_sample(struct steroid_dsp_pool *pool, uint32_t sample_id);

/* Acquire/create per-sample stereo mix bus for current audio block (size count*2 int32s) */
int32_t *steroid_dsp_acquire_bus(struct steroid_dsp_pool *pool, uint32_t sample_id,
	uint32_t count, int master_chan);

/* Run strict chain (EQ -> DB -> Echo -> Reverb) for all active/tail buses and mix into csf */
void steroid_dsp_process_and_mix(struct song *csf, uint32_t count);

bool steroid_dsp_has_active_tails(const struct steroid_dsp_pool *pool);

/* Unit-testable direct float processing entry point */
void steroid_dsp_process_block_direct(struct steroid_dsp_pool *pool, uint32_t sample_id,
	const steroid_sample_fx_t *fx, float *left, float *right,
	uint32_t frames, uint32_t sample_rate);

#endif /* SCHISM_STEROID_DSP_H_ */
