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

#include "headers.h"
#include "steroid_dsp.h"
#include "player/sndfile.h"
#include "atomic.h"
#include "mt.h"
#include "util.h"

#include <rubberband/rubberband-c.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STRETCH_CACHE_MAX_ENTRIES 64
#define STRETCH_CACHE_MAX_BYTES   (64u * 1024u * 1024u)
#define RB_CHUNK_FRAMES           1024

typedef struct pitch_cache_key {
	uint32_t sample_id;
	uint32_t smp_length;
	uint32_t c5speed;
	uint32_t fmt_flags;
	int16_t  pitch_semitones;
	int16_t  pitch_cents;
	float    pitch_target_sec;
	uint8_t  keep_formant;
	uint8_t  wrap_loop;
	uint32_t revision;
} pitch_cache_key_t;

typedef struct pitch_cache_entry {
	uint64_t          hash;
	pitch_cache_key_t key;
	stretch_buffer_t *buf;
	size_t            bytes;
	uint64_t          last_used;
	bool              occupied;
} pitch_cache_entry_t;

typedef struct pitch_job {
	bool              pending;
	uint32_t          sample_id;
	uint64_t          hash;
	pitch_cache_key_t key;
	uint64_t          epoch;
	uint32_t          src_frames;
	uint32_t          channels;
	float            *in_ch[2];
} pitch_job_t;

static struct {
	bool               initialized;
	bool               quit;
	bool               worker_busy;
	uint32_t           active_sample_id;
	uint64_t           active_hash;
	pitch_cache_key_t  active_key;
	uint64_t           epoch;
	uint64_t           lru_clock;

	mt_mutex_t        *mutex;
	mt_cond_t         *work_cond;
	mt_cond_t         *idle_cond;
	mt_thread_t       *thread;

	pitch_cache_entry_t cache[STRETCH_CACHE_MAX_ENTRIES];
	uint32_t            cache_count;
	size_t              cache_bytes;

	stretch_buffer_t   *latest_by_sample[MAX_SAMPLES];
	uint32_t            latest_smp_length[MAX_SAMPLES];
	uint32_t            latest_c5speed[MAX_SAMPLES];
	uint32_t            latest_fmt_flags[MAX_SAMPLES];

	pitch_job_t         queue[MAX_SAMPLES];
	uint32_t            pending_count;
} g_stretch;

static uint64_t fnv1a_64_bytes(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint64_t h = UINT64_C(14695981039346656037);
	for (size_t i = 0; i < len; i++) {
		h ^= (uint64_t)p[i];
		h *= UINT64_C(1099511628211);
	}
	return h;
}

static uint64_t build_cache_key(uint32_t sample_id, const song_sample_t *smp,
	pitch_cache_key_t *out_key)
{
	const steroid_sample_fx_t *fx = &smp->steroid_fx;
	float tsec = (fx->pitch_target_sec > 0.0f && isfinite(fx->pitch_target_sec))
		? fx->pitch_target_sec
		: 0.0f;
	if (tsec == 0.0f)
		tsec = 0.0f; /* normalize -0.0f to +0.0f */

	memset(out_key, 0, sizeof(*out_key));
	out_key->sample_id        = sample_id;
	out_key->smp_length       = smp->length;
	out_key->c5speed          = smp->c5speed;
	out_key->fmt_flags        = smp->flags & (CHN_16BIT | CHN_STEREO);
	out_key->pitch_semitones  = (int16_t)CLAMP(fx->pitch_semitones, -24, 24);
	out_key->pitch_cents      = (int16_t)CLAMP(fx->pitch_cents, -100, 100);
	out_key->pitch_target_sec = tsec;
	out_key->keep_formant     = fx->pitch_keep_formant ? 1 : 0;
	out_key->wrap_loop        = fx->pitch_wrap_loop ? 1 : 0;
	out_key->revision         = fx->revision;

	return fnv1a_64_bytes(out_key, sizeof(*out_key));
}

static size_t calc_buffer_bytes(const stretch_buffer_t *buf)
{
	if (!buf)
		return 0;
	return sizeof(stretch_buffer_t)
		+ ((size_t)buf->length + (size_t)(2 * STRETCH_GUARD_FRAMES))
		* (size_t)buf->channels * sizeof(int16_t);
}

static bool extract_full_sample(const song_sample_t *smp,
	float **out_ch0, float **out_ch1, uint32_t *out_frames, uint32_t *out_channels)
{
	uint32_t frames;
	uint32_t channels;
	float *ch0;
	float *ch1 = NULL;

	if (!smp || !smp->data || smp->length == 0 || (smp->flags & CHN_ADLIB))
		return false;

	frames = smp->length;
	channels = (smp->flags & CHN_STEREO) ? 2u : 1u;

	ch0 = (float *)malloc((size_t)frames * sizeof(float));
	if (!ch0)
		return false;

	if (channels == 2u) {
		ch1 = (float *)malloc((size_t)frames * sizeof(float));
		if (!ch1) {
			free(ch0);
			return false;
		}
	}

	if (smp->flags & CHN_16BIT) {
		const int16_t *src = (const int16_t *)smp->data;
		if (channels == 2u) {
			for (uint32_t i = 0; i < frames; i++) {
				ch0[i] = (float)src[i * 2 + 0] * (1.0f / 32768.0f);
				ch1[i] = (float)src[i * 2 + 1] * (1.0f / 32768.0f);
			}
		} else {
			for (uint32_t i = 0; i < frames; i++) {
				ch0[i] = (float)src[i] * (1.0f / 32768.0f);
			}
		}
	} else {
		const int8_t *src = (const int8_t *)smp->data;
		if (channels == 2u) {
			for (uint32_t i = 0; i < frames; i++) {
				ch0[i] = (float)src[i * 2 + 0] * (1.0f / 128.0f);
				ch1[i] = (float)src[i * 2 + 1] * (1.0f / 128.0f);
			}
		} else {
			for (uint32_t i = 0; i < frames; i++) {
				ch0[i] = (float)src[i] * (1.0f / 128.0f);
			}
		}
	}

	*out_ch0 = ch0;
	*out_ch1 = ch1;
	*out_frames = frames;
	*out_channels = channels;
	return true;
}

static uint32_t drain_rubberband(RubberBandState rb, uint32_t channels,
	float *out_ch[2], uint32_t out_cap, uint32_t *skip_rem, uint32_t *written)
{
	float ret_l[RB_CHUNK_FRAMES];
	float ret_r[RB_CHUNK_FRAMES];
	float *ret_ptrs[2];
	int avail;

	ret_ptrs[0] = ret_l;
	ret_ptrs[1] = (channels == 2u) ? ret_r : ret_l;

	while ((avail = rubberband_available(rb)) > 0) {
		uint32_t want = (uint32_t)avail;
		if (want > RB_CHUNK_FRAMES)
			want = RB_CHUNK_FRAMES;
		uint32_t got = rubberband_retrieve(rb, ret_ptrs, want);
		if (got == 0)
			break;

		uint32_t off = 0;
		if (*skip_rem > 0) {
			uint32_t drop = (*skip_rem < got) ? *skip_rem : got;
			*skip_rem -= drop;
			off += drop;
		}
		if (off < got && *written < out_cap) {
			uint32_t copy_n = got - off;
			if (*written + copy_n > out_cap)
				copy_n = out_cap - *written;
			memcpy(out_ch[0] + *written, ret_l + off, copy_n * sizeof(float));
			if (channels == 2u)
				memcpy(out_ch[1] + *written, ret_r + off, copy_n * sizeof(float));
			*written += copy_n;
		}
	}
	return *written;
}

static uint32_t run_rubberband_pass(const float *in_ch[2], uint32_t src_frames,
	uint32_t channels, uint32_t src_rate, double timeRatio, double pitchScale,
	RubberBandOptions opts, float *out_ch[2], uint32_t expected_out)
{
	RubberBandState rb = rubberband_new(src_rate, channels, opts, timeRatio, pitchScale);
	if (!rb)
		return 0;

	rubberband_set_expected_input_duration(rb, src_frames);

	const float *ptrs[2];
	for (uint32_t off = 0; off < src_frames; ) {
		uint32_t chunk = src_frames - off;
		if (chunk > RB_CHUNK_FRAMES)
			chunk = RB_CHUNK_FRAMES;
		ptrs[0] = in_ch[0] + off;
		ptrs[1] = (channels == 2u) ? (in_ch[1] + off) : NULL;
		int is_final = (off + chunk >= src_frames) ? 1 : 0;
		rubberband_study(rb, ptrs, chunk, is_final);
		off += chunk;
	}

	uint32_t start_pad = rubberband_get_preferred_start_pad(rb);
	uint32_t skip_rem  = rubberband_get_start_delay(rb);
	uint32_t written   = 0;

	if (start_pad > 0) {
		float zeros[RB_CHUNK_FRAMES];
		memset(zeros, 0, sizeof(zeros));
		const float *zptrs[2] = { zeros, (channels == 2u) ? zeros : NULL };
		uint32_t rem = start_pad;
		while (rem > 0) {
			uint32_t chunk = (rem > RB_CHUNK_FRAMES) ? RB_CHUNK_FRAMES : rem;
			rubberband_process(rb, zptrs, chunk, 0);
			drain_rubberband(rb, channels, out_ch, expected_out, &skip_rem, &written);
			rem -= chunk;
		}
	}

	for (uint32_t off = 0; off < src_frames; ) {
		uint32_t chunk = src_frames - off;
		if (chunk > RB_CHUNK_FRAMES)
			chunk = RB_CHUNK_FRAMES;
		ptrs[0] = in_ch[0] + off;
		ptrs[1] = (channels == 2u) ? (in_ch[1] + off) : NULL;
		int is_final = (off + chunk >= src_frames) ? 1 : 0;
		rubberband_process(rb, ptrs, chunk, is_final);
		drain_rubberband(rb, channels, out_ch, expected_out, &skip_rem, &written);
		off += chunk;
	}

	drain_rubberband(rb, channels, out_ch, expected_out, &skip_rem, &written);
	rubberband_delete(rb);
	return written;
}

static stretch_buffer_t *render_pitch_buffer(const pitch_cache_key_t *key,
	uint64_t hash, const float *in_ch0, const float *in_ch1,
	uint32_t src_frames, uint32_t channels)
{
	if (!key || !in_ch0 || src_frames == 0 || (channels != 1u && channels != 2u))
		return NULL;

	uint32_t raw_rate = key->c5speed ? key->c5speed : 44100u;
	uint32_t src_rate = CLAMP(raw_rate, 8000u, 192000u);

	double orig_sec = (double)src_frames / (double)src_rate;
	double target_sec = (key->pitch_target_sec > 0.0f)
		? CLAMP((double)key->pitch_target_sec, 0.02, 60.0)
		: orig_sec;
	double timeRatio = CLAMP(target_sec / orig_sec, 0.125, 16.0);
	double pitchScale = CLAMP(
		pow(2.0, ((double)key->pitch_semitones + (double)key->pitch_cents / 100.0) / 12.0),
		0.25, 4.0);

	long long ll_out = llround((double)src_frames * timeRatio);
	uint32_t expected_out = (ll_out > 0) ? (uint32_t)ll_out : 1u;

	float *out_ch[2] = { NULL, NULL };
	out_ch[0] = (float *)calloc((size_t)expected_out, sizeof(float));
	if (!out_ch[0])
		return NULL;
	if (channels == 2u) {
		out_ch[1] = (float *)calloc((size_t)expected_out, sizeof(float));
		if (!out_ch[1]) {
			free(out_ch[0]);
			return NULL;
		}
	}

	const float *in_ptrs[2] = { in_ch0, in_ch1 };

	if (key->pitch_semitones == 0 && key->pitch_cents == 0 && fabs(timeRatio - 1.0) < 1e-6) {
		uint32_t copy_n = (src_frames < expected_out) ? src_frames : expected_out;
		memcpy(out_ch[0], in_ch0, (size_t)copy_n * sizeof(float));
		if (channels == 2u && in_ch1)
			memcpy(out_ch[1], in_ch1, (size_t)copy_n * sizeof(float));
	} else {
		RubberBandOptions base_opts = RubberBandOptionProcessOffline
			| RubberBandOptionPitchHighQuality
			| RubberBandOptionWindowStandard
			| (key->keep_formant ? RubberBandOptionFormantPreserved : RubberBandOptionFormantShifted);
		RubberBandOptions eng_opt = (src_frames < 256u)
			? RubberBandOptionEngineFaster
			: RubberBandOptionEngineFiner;

		uint32_t written = run_rubberband_pass(in_ptrs, src_frames, channels, src_rate,
			timeRatio, pitchScale, base_opts | eng_opt, out_ch, expected_out);

		if (written == 0 && eng_opt == RubberBandOptionEngineFiner) {
			memset(out_ch[0], 0, (size_t)expected_out * sizeof(float));
			if (channels == 2u)
				memset(out_ch[1], 0, (size_t)expected_out * sizeof(float));
			written = run_rubberband_pass(in_ptrs, src_frames, channels, src_rate,
				timeRatio, pitchScale, base_opts | RubberBandOptionEngineFaster, out_ch, expected_out);
		}

		if (written == 0 && src_frames > 0) {
			/* Ultra-short sample linear fallback */
			for (uint32_t i = 0; i < expected_out; i++) {
				double pos = (expected_out > 1)
					? ((double)i * (double)(src_frames - 1) / (double)(expected_out - 1))
					: 0.0;
				uint32_t idx = (uint32_t)pos;
				float frac = (float)(pos - (double)idx);
				uint32_t next = (idx + 1u < src_frames) ? (idx + 1u) : idx;
				out_ch[0][i] = in_ch0[idx] + frac * (in_ch0[next] - in_ch0[idx]);
				if (channels == 2u && in_ch1)
					out_ch[1][i] = in_ch1[idx] + frac * (in_ch1[next] - in_ch1[idx]);
			}
		}
	}

	/* 2.5 ms cosine anti-click fades */
	uint32_t ramp = (uint32_t)llround((double)src_rate * 0.0025);
	if (ramp > expected_out / 4u)
		ramp = expected_out / 4u;
	if (ramp < 4u && expected_out >= 16u)
		ramp = 4u;

	if (ramp > 0u) {
		for (uint32_t i = 0; i < ramp; i++) {
			float g_in  = 0.5f * (1.0f - cosf((float)M_PI * (float)i / (float)ramp));
			float g_out = 0.5f * (1.0f + cosf((float)M_PI * (float)(i + 1u) / (float)ramp));
			uint32_t tail_idx = expected_out - ramp + i;
			out_ch[0][i]        *= g_in;
			out_ch[0][tail_idx] *= g_out;
			if (channels == 2u) {
				out_ch[1][i]        *= g_in;
				out_ch[1][tail_idx] *= g_out;
			}
		}
	}

	size_t total_frames = (size_t)expected_out + (size_t)(2 * STRETCH_GUARD_FRAMES);
	int16_t *pcm_alloc = (int16_t *)calloc(total_frames * (size_t)channels, sizeof(int16_t));
	stretch_buffer_t *buf = (stretch_buffer_t *)calloc(1, sizeof(stretch_buffer_t));
	if (!pcm_alloc || !buf) {
		free(pcm_alloc);
		free(buf);
		free(out_ch[0]);
		free(out_ch[1]);
		return NULL;
	}

	int16_t *pcm_data = pcm_alloc + (STRETCH_GUARD_FRAMES * channels);

	for (uint32_t i = 0; i < expected_out; i++) {
		double s0 = out_ch[0][i];
		if (!isfinite(s0)) s0 = 0.0;
		s0 = CLAMP(s0, -1.0, 1.0) * 32767.0;
		pcm_data[i * channels + 0] = (int16_t)llround(s0);
		if (channels == 2u) {
			double s1 = out_ch[1][i];
			if (!isfinite(s1)) s1 = 0.0;
			s1 = CLAMP(s1, -1.0, 1.0) * 32767.0;
			pcm_data[i * channels + 1] = (int16_t)llround(s1);
		}
	}

	/* Leading & trailing 16-frame guard buffers */
	if (key->wrap_loop) {
		for (uint32_t g = 0; g < STRETCH_GUARD_FRAMES; g++) {
			uint32_t lead_idx = (expected_out >= STRETCH_GUARD_FRAMES)
				? (expected_out - STRETCH_GUARD_FRAMES + g)
				: (g % expected_out);
			uint32_t trail_idx = g % expected_out;
			for (uint32_t c = 0; c < channels; c++) {
				pcm_alloc[g * channels + c] = pcm_data[lead_idx * channels + c];
				pcm_data[(expected_out + g) * channels + c] = pcm_data[trail_idx * channels + c];
			}
		}
	} else {
		for (uint32_t g = 0; g < STRETCH_GUARD_FRAMES; g++) {
			for (uint32_t c = 0; c < channels; c++) {
				pcm_alloc[g * channels + c] = pcm_data[c];
				pcm_data[(expected_out + g) * channels + c] = 0;
			}
		}
	}

	free(out_ch[0]);
	free(out_ch[1]);

	buf->pcm_alloc   = pcm_alloc;
	buf->pcm_data    = pcm_data;
	buf->length      = expected_out;
	buf->channels    = channels;
	buf->sample_rate = src_rate;
	buf->cache_hash  = hash;
	buf->refcount    = 1;
	return buf;
}

/* Caller must hold g_stretch.mutex */
static pitch_cache_entry_t *cache_find_locked(uint64_t hash, const pitch_cache_key_t *key)
{
	for (uint32_t i = 0; i < STRETCH_CACHE_MAX_ENTRIES; i++) {
		pitch_cache_entry_t *e = &g_stretch.cache[i];
		if (e->occupied && e->hash == hash && memcmp(&e->key, key, sizeof(*key)) == 0)
			return e;
	}
	return NULL;
}

/* Caller must hold g_stretch.mutex */
static void cache_evict_one_locked(void)
{
	int victim = -1;
	uint64_t oldest = UINT64_MAX;
	for (uint32_t i = 0; i < STRETCH_CACHE_MAX_ENTRIES; i++) {
		if (g_stretch.cache[i].occupied && g_stretch.cache[i].last_used < oldest) {
			oldest = g_stretch.cache[i].last_used;
			victim = (int)i;
		}
	}
	if (victim >= 0) {
		pitch_cache_entry_t *e = &g_stretch.cache[victim];
		stretch_buf_unref(e->buf);
		g_stretch.cache_bytes -= e->bytes;
		g_stretch.cache_count--;
		memset(e, 0, sizeof(*e));
	}
}

/* Caller must hold g_stretch.mutex */
static void cache_insert_locked(uint64_t hash, const pitch_cache_key_t *key,
	stretch_buffer_t *buf)
{
	if (!buf)
		return;

	uint32_t sid = key->sample_id;
	if (sid > 0 && sid < MAX_SAMPLES) {
		stretch_buf_unref(g_stretch.latest_by_sample[sid]);
		g_stretch.latest_by_sample[sid] = stretch_buf_ref(buf);
		g_stretch.latest_smp_length[sid] = key->smp_length;
		g_stretch.latest_c5speed[sid]    = key->c5speed;
		g_stretch.latest_fmt_flags[sid]  = key->fmt_flags;
	}

	pitch_cache_entry_t *existing = cache_find_locked(hash, key);
	if (existing) {
		existing->last_used = ++g_stretch.lru_clock;
		return;
	}

	size_t bytes = calc_buffer_bytes(buf);
	while (g_stretch.cache_count >= STRETCH_CACHE_MAX_ENTRIES
		|| (g_stretch.cache_count > 0 && g_stretch.cache_bytes + bytes > STRETCH_CACHE_MAX_BYTES)) {
		cache_evict_one_locked();
	}

	int slot = -1;
	for (uint32_t i = 0; i < STRETCH_CACHE_MAX_ENTRIES; i++) {
		if (!g_stretch.cache[i].occupied) {
			slot = (int)i;
			break;
		}
	}
	if (slot < 0) {
		cache_evict_one_locked();
		for (uint32_t i = 0; i < STRETCH_CACHE_MAX_ENTRIES; i++) {
			if (!g_stretch.cache[i].occupied) {
				slot = (int)i;
				break;
			}
		}
	}
	if (slot >= 0) {
		pitch_cache_entry_t *e = &g_stretch.cache[slot];
		e->hash      = hash;
		e->key       = *key;
		e->buf       = stretch_buf_ref(buf);
		e->bytes     = bytes;
		e->last_used = ++g_stretch.lru_clock;
		e->occupied  = true;
		g_stretch.cache_count++;
		g_stretch.cache_bytes += bytes;
	}
}

/* Caller must hold g_stretch.mutex */
static void clear_cache_and_queue_locked(void)
{
	g_stretch.epoch++;

	for (uint32_t i = 0; i < MAX_SAMPLES; i++) {
		if (g_stretch.queue[i].pending) {
			free(g_stretch.queue[i].in_ch[0]);
			free(g_stretch.queue[i].in_ch[1]);
			memset(&g_stretch.queue[i], 0, sizeof(g_stretch.queue[i]));
		}
		if (g_stretch.latest_by_sample[i]) {
			stretch_buf_unref(g_stretch.latest_by_sample[i]);
			g_stretch.latest_by_sample[i] = NULL;
		}
		g_stretch.latest_smp_length[i] = 0;
		g_stretch.latest_c5speed[i]    = 0;
		g_stretch.latest_fmt_flags[i]  = 0;
	}
	g_stretch.pending_count = 0;

	for (uint32_t i = 0; i < STRETCH_CACHE_MAX_ENTRIES; i++) {
		if (g_stretch.cache[i].occupied) {
			stretch_buf_unref(g_stretch.cache[i].buf);
			memset(&g_stretch.cache[i], 0, sizeof(g_stretch.cache[i]));
		}
	}
	g_stretch.cache_count = 0;
	g_stretch.cache_bytes = 0;
}

static int stretch_worker_thread(SCHISM_UNUSED void *userdata)
{
	mt_mutex_lock(g_stretch.mutex);

	for (;;) {
		while (!g_stretch.quit && g_stretch.pending_count == 0) {
			mt_cond_signal(g_stretch.idle_cond);
			mt_cond_wait(g_stretch.work_cond, g_stretch.mutex);
		}

		if (g_stretch.quit)
			break;

		/* Pick next pending job */
		pitch_job_t job;
		memset(&job, 0, sizeof(job));
		bool found = false;
		for (uint32_t i = 1; i < MAX_SAMPLES; i++) {
			if (g_stretch.queue[i].pending) {
				job = g_stretch.queue[i];
				memset(&g_stretch.queue[i], 0, sizeof(g_stretch.queue[i]));
				g_stretch.pending_count--;
				found = true;
				break;
			}
		}
		if (!found) {
			g_stretch.pending_count = 0;
			continue;
		}

		g_stretch.worker_busy      = true;
		g_stretch.active_sample_id = job.sample_id;
		g_stretch.active_hash      = job.hash;
		g_stretch.active_key       = job.key;

		mt_mutex_unlock(g_stretch.mutex);

		stretch_buffer_t *buf = render_pitch_buffer(&job.key, job.hash,
			job.in_ch[0], job.in_ch[1], job.src_frames, job.channels);

		free(job.in_ch[0]);
		free(job.in_ch[1]);

		mt_mutex_lock(g_stretch.mutex);

		if (buf) {
			if (!g_stretch.quit && job.epoch == g_stretch.epoch)
				cache_insert_locked(job.hash, &job.key, buf);
			stretch_buf_unref(buf);
		}

		g_stretch.worker_busy      = false;
		g_stretch.active_sample_id = 0;
		g_stretch.active_hash      = 0;
		memset(&g_stretch.active_key, 0, sizeof(g_stretch.active_key));

		if (g_stretch.pending_count == 0)
			mt_cond_signal(g_stretch.idle_cond);
	}

	g_stretch.worker_busy = false;
	mt_cond_signal(g_stretch.idle_cond);
	mt_mutex_unlock(g_stretch.mutex);
	return 0;
}

void stretch_engine_init(void)
{
	if (g_stretch.initialized)
		return;

	rubberband_set_default_debug_level(0);
	memset(&g_stretch, 0, sizeof(g_stretch));

	g_stretch.mutex     = mt_mutex_create();
	g_stretch.work_cond = mt_cond_create();
	g_stretch.idle_cond = mt_cond_create();
	if (!g_stretch.mutex || !g_stretch.work_cond || !g_stretch.idle_cond) {
		if (g_stretch.idle_cond) mt_cond_delete(g_stretch.idle_cond);
		if (g_stretch.work_cond) mt_cond_delete(g_stretch.work_cond);
		if (g_stretch.mutex)     mt_mutex_delete(g_stretch.mutex);
		memset(&g_stretch, 0, sizeof(g_stretch));
		return;
	}

	g_stretch.initialized = true;
	g_stretch.thread = mt_thread_create(stretch_worker_thread, "SteroidPitch", NULL);
	if (!g_stretch.thread) {
		mt_cond_delete(g_stretch.idle_cond);
		mt_cond_delete(g_stretch.work_cond);
		mt_mutex_delete(g_stretch.mutex);
		memset(&g_stretch, 0, sizeof(g_stretch));
	}
}

void stretch_engine_quit(void)
{
	if (!g_stretch.initialized)
		return;

	mt_mutex_lock(g_stretch.mutex);
	g_stretch.quit = true;
	clear_cache_and_queue_locked();
	mt_cond_signal(g_stretch.work_cond);
	mt_mutex_unlock(g_stretch.mutex);

	if (g_stretch.thread) {
		mt_thread_wait(g_stretch.thread, NULL);
		g_stretch.thread = NULL;
	}

	mt_mutex_lock(g_stretch.mutex);
	clear_cache_and_queue_locked();
	mt_mutex_unlock(g_stretch.mutex);

	mt_cond_delete(g_stretch.idle_cond);
	mt_cond_delete(g_stretch.work_cond);
	mt_mutex_delete(g_stretch.mutex);
	memset(&g_stretch, 0, sizeof(g_stretch));
}

void stretch_engine_clear_cache(void)
{
	if (!g_stretch.initialized)
		return;

	mt_mutex_lock(g_stretch.mutex);
	clear_cache_and_queue_locked();
	mt_cond_signal(g_stretch.idle_cond);
	mt_mutex_unlock(g_stretch.mutex);
}

void stretch_engine_wait_idle(void)
{
	if (!g_stretch.initialized)
		return;

	mt_mutex_lock(g_stretch.mutex);
	while (!g_stretch.quit && (g_stretch.pending_count > 0 || g_stretch.worker_busy))
		mt_cond_wait(g_stretch.idle_cond, g_stretch.mutex);
	mt_mutex_unlock(g_stretch.mutex);
}

stretch_buffer_t *stretch_buf_ref(stretch_buffer_t *buf)
{
	if (!buf)
		return NULL;
	atm_inc((struct atm *)&buf->refcount);
	return buf;
}

void stretch_buf_unref(stretch_buffer_t *buf)
{
	if (!buf)
		return;
	if (atm_dec((struct atm *)&buf->refcount) <= 1) {
		free(buf->pcm_alloc);
		free(buf);
	}
}

void steroid_pitch_request(const struct song *csf, uint32_t sample_id)
{
	if (!g_stretch.initialized || !csf || sample_id == 0 || sample_id >= MAX_SAMPLES)
		return;

	const song_sample_t *smp = &csf->samples[sample_id];
	if (!steroid_fx_pitch_active(smp))
		return;

	pitch_cache_key_t key;
	uint64_t hash = build_cache_key(sample_id, smp, &key);

	mt_mutex_lock(g_stretch.mutex);
	if (g_stretch.quit || cache_find_locked(hash, &key) != NULL) {
		mt_mutex_unlock(g_stretch.mutex);
		return;
	}
	if (g_stretch.queue[sample_id].pending
		&& g_stretch.queue[sample_id].hash == hash
		&& memcmp(&g_stretch.queue[sample_id].key, &key, sizeof(key)) == 0) {
		mt_mutex_unlock(g_stretch.mutex);
		return;
	}
	if (!g_stretch.queue[sample_id].pending
		&& g_stretch.worker_busy
		&& g_stretch.active_sample_id == sample_id
		&& g_stretch.active_hash == hash
		&& memcmp(&g_stretch.active_key, &key, sizeof(key)) == 0) {
		mt_mutex_unlock(g_stretch.mutex);
		return;
	}
	mt_mutex_unlock(g_stretch.mutex);

	/* Copy full PCM on caller thread so worker never touches song_t */
	float *in_ch0 = NULL;
	float *in_ch1 = NULL;
	uint32_t src_frames = 0;
	uint32_t channels = 0;
	if (!extract_full_sample(smp, &in_ch0, &in_ch1, &src_frames, &channels))
		return;

	mt_mutex_lock(g_stretch.mutex);
	if (g_stretch.quit || cache_find_locked(hash, &key) != NULL) {
		if (!g_stretch.quit && g_stretch.queue[sample_id].pending) {
			free(g_stretch.queue[sample_id].in_ch[0]);
			free(g_stretch.queue[sample_id].in_ch[1]);
			memset(&g_stretch.queue[sample_id], 0, sizeof(g_stretch.queue[sample_id]));
			g_stretch.pending_count--;
			if (g_stretch.pending_count == 0 && !g_stretch.worker_busy)
				mt_cond_signal(g_stretch.idle_cond);
		}
		mt_mutex_unlock(g_stretch.mutex);
		free(in_ch0);
		free(in_ch1);
		return;
	}

	pitch_job_t *slot = &g_stretch.queue[sample_id];
	if (slot->pending) {
		free(slot->in_ch[0]);
		free(slot->in_ch[1]);
	} else {
		g_stretch.pending_count++;
	}

	slot->pending    = true;
	slot->sample_id  = sample_id;
	slot->hash       = hash;
	slot->key        = key;
	slot->epoch      = g_stretch.epoch;
	slot->src_frames = src_frames;
	slot->channels   = channels;
	slot->in_ch[0]   = in_ch0;
	slot->in_ch[1]   = in_ch1;

	mt_cond_signal(g_stretch.work_cond);
	mt_mutex_unlock(g_stretch.mutex);
}

stretch_buffer_t *steroid_pitch_lookup(const struct song *csf, uint32_t sample_id)
{
	if (!g_stretch.initialized || !csf || sample_id == 0 || sample_id >= MAX_SAMPLES)
		return NULL;

	const song_sample_t *smp = &csf->samples[sample_id];
	if (!steroid_fx_pitch_active(smp))
		return NULL;

	pitch_cache_key_t key;
	uint64_t hash = build_cache_key(sample_id, smp, &key);
	stretch_buffer_t *res = NULL;

	mt_mutex_lock(g_stretch.mutex);
	pitch_cache_entry_t *e = cache_find_locked(hash, &key);
	if (e) {
		e->last_used = ++g_stretch.lru_clock;
		res = stretch_buf_ref(e->buf);
	} else {
		bool sample_busy = g_stretch.queue[sample_id].pending
			|| (g_stretch.worker_busy && g_stretch.active_sample_id == sample_id);
		if (sample_busy && g_stretch.latest_by_sample[sample_id]
			&& g_stretch.latest_smp_length[sample_id] == key.smp_length
			&& g_stretch.latest_c5speed[sample_id] == key.c5speed
			&& g_stretch.latest_fmt_flags[sample_id] == key.fmt_flags) {
			res = stretch_buf_ref(g_stretch.latest_by_sample[sample_id]);
		}
	}
	mt_mutex_unlock(g_stretch.mutex);
	return res;
}

stretch_buffer_t *steroid_pitch_render_sync(const struct song *csf, uint32_t sample_id)
{
	if (!csf || sample_id == 0 || sample_id >= MAX_SAMPLES)
		return NULL;

	const song_sample_t *smp = &csf->samples[sample_id];
	if (!steroid_fx_pitch_active(smp))
		return NULL;

	pitch_cache_key_t key;
	uint64_t hash = build_cache_key(sample_id, smp, &key);

	if (g_stretch.initialized) {
		mt_mutex_lock(g_stretch.mutex);
		pitch_cache_entry_t *e = cache_find_locked(hash, &key);
		if (e) {
			e->last_used = ++g_stretch.lru_clock;
			stretch_buffer_t *hit = stretch_buf_ref(e->buf);
			mt_mutex_unlock(g_stretch.mutex);
			return hit;
		}
		mt_mutex_unlock(g_stretch.mutex);
	}

	float *in_ch0 = NULL;
	float *in_ch1 = NULL;
	uint32_t src_frames = 0;
	uint32_t channels = 0;
	if (!extract_full_sample(smp, &in_ch0, &in_ch1, &src_frames, &channels))
		return NULL;

	stretch_buffer_t *buf = render_pitch_buffer(&key, hash, in_ch0, in_ch1,
		src_frames, channels);
	free(in_ch0);
	free(in_ch1);

	if (!buf)
		return NULL;

	if (g_stretch.initialized) {
		mt_mutex_lock(g_stretch.mutex);
		if (!g_stretch.quit)
			cache_insert_locked(hash, &key, buf);
		mt_mutex_unlock(g_stretch.mutex);
	}
	return buf;
}

void steroid_pitch_prewarm_song(const struct song *csf)
{
	if (!csf)
		return;

	for (uint32_t i = 1; i < MAX_SAMPLES; i++) {
		if (steroid_fx_pitch_active(&csf->samples[i]))
			steroid_pitch_request(csf, i);
	}
}
