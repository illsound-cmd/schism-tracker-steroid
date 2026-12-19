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
#include "bits.h"
#include "disko.h"
#include "slurp.h"
#include "steroid.h"
#include "player/sndfile.h"

#include <math.h>
#include <string.h>

#define STEROID_IT_ENTRY_SIZE 104u
#define STEROID_IT_HEADER_AND_FOOTER_SIZE 20u
#define STEROID_IT_MIN_CHUNK_SIZE 28u

static inline float clamp_f32(float v, float def, float lo, float hi)
{
	if (!isfinite(v))
		return def;
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static inline bool f32_near(float a, float b)
{
	return isfinite(a) && fabsf(a - b) <= 1e-4f;
}

static inline void put_u16le(uint8_t *dst, uint16_t v)
{
	v = bswapLE16(v);
	memcpy(dst, &v, sizeof(v));
}

static inline void put_u32le(uint8_t *dst, uint32_t v)
{
	v = bswapLE32(v);
	memcpy(dst, &v, sizeof(v));
}

static inline void put_f32le(uint8_t *dst, float f)
{
	uint32_t u;
	memcpy(&u, &f, sizeof(u));
	u = bswapLE32(u);
	memcpy(dst, &u, sizeof(u));
}

static inline uint16_t get_u16le(const uint8_t *src)
{
	uint16_t v;
	memcpy(&v, src, sizeof(v));
	return bswapLE16(v);
}

static inline int16_t get_i16le(const uint8_t *src)
{
	uint16_t u = get_u16le(src);
	int16_t s;
	memcpy(&s, &u, sizeof(s));
	return s;
}

static inline uint32_t get_u32le(const uint8_t *src)
{
	uint32_t v;
	memcpy(&v, src, sizeof(v));
	return bswapLE32(v);
}

static inline float get_f32le(const uint8_t *src)
{
	uint32_t u = get_u32le(src);
	float f;
	memcpy(&f, &u, sizeof(f));
	return f;
}

void steroid_fx_init_defaults(steroid_sample_fx_t *fx)
{
	if (!fx)
		return;

	memset(fx, 0, sizeof(*fx));
	fx->echo_taps = STEROID_TAP_A;
	fx->db_fms_mode = STEROID_DB_MED;
	fx->echo_delay_ms = 300.0f;
	fx->echo_fbk = 40.0f;
	fx->echo_spread = 25.0f;
	fx->echo_mod = 15.0f;
	fx->echo_eq = 50.0f;
	fx->rev_predelay_ms = 20.0f;
	fx->rev_decay_sec = 2.5f;
	fx->rev_damp = 35.0f;
	fx->rev_shape = 50.0f;
	fx->rev_diff = 70.0f;
	fx->rev_mod = 25.0f;
	fx->rev_eq = 50.0f;
}

void steroid_fx_clamp(steroid_sample_fx_t *fx)
{
	if (!fx)
		return;

	fx->echo_taps &= 0x0F;
	if (fx->db_fms_mode > STEROID_DB_SLOW)
		fx->db_fms_mode = STEROID_DB_SLOW;

	fx->pitch_semitones = (int16_t)CLAMP(fx->pitch_semitones, -24, 24);
	fx->pitch_cents = (int16_t)CLAMP(fx->pitch_cents, -100, 100);
	if (!isfinite(fx->pitch_target_sec) || fx->pitch_target_sec <= 0.0f) {
		fx->pitch_target_sec = 0.0f;
	} else {
		fx->pitch_target_sec = CLAMP(fx->pitch_target_sec, 0.02f, 60.0f);
	}
	fx->pitch_keep_formant = !!fx->pitch_keep_formant;
	fx->pitch_wrap_loop = !!fx->pitch_wrap_loop;

	fx->eq_low_db  = clamp_f32(fx->eq_low_db,  0.0f, -12.0f, 12.0f);
	fx->eq_mid_db  = clamp_f32(fx->eq_mid_db,  0.0f, -12.0f, 12.0f);
	fx->eq_hi_db   = clamp_f32(fx->eq_hi_db,   0.0f, -12.0f, 12.0f);

	fx->db_comp    = clamp_f32(fx->db_comp,    0.0f,   0.0f, 100.0f);
	fx->db_make_db = clamp_f32(fx->db_make_db, 0.0f, -12.0f,  24.0f);

	fx->echo_mix      = clamp_f32(fx->echo_mix,      0.0f,  0.0f,  100.0f);
	fx->echo_delay_ms = clamp_f32(fx->echo_delay_ms, 300.0f, 10.0f, 1500.0f);
	fx->echo_fbk      = clamp_f32(fx->echo_fbk,      40.0f,  0.0f,   95.0f);
	fx->echo_spread   = clamp_f32(fx->echo_spread,   25.0f,  0.0f,  100.0f);
	fx->echo_drive    = clamp_f32(fx->echo_drive,    0.0f,   0.0f,  100.0f);
	fx->echo_mod      = clamp_f32(fx->echo_mod,      15.0f,  0.0f,  100.0f);
	fx->echo_diff     = clamp_f32(fx->echo_diff,     0.0f,   0.0f,  100.0f);
	fx->echo_eq       = clamp_f32(fx->echo_eq,       50.0f,  0.0f,  100.0f);

	fx->rev_mix         = clamp_f32(fx->rev_mix,         0.0f,  0.0f, 100.0f);
	fx->rev_predelay_ms = clamp_f32(fx->rev_predelay_ms, 20.0f, 0.0f, 200.0f);
	fx->rev_decay_sec   = clamp_f32(fx->rev_decay_sec,   2.5f,  0.2f, 12.0f);
	fx->rev_damp        = clamp_f32(fx->rev_damp,        35.0f, 0.0f, 100.0f);
	fx->rev_shape       = clamp_f32(fx->rev_shape,       50.0f, 0.0f, 100.0f);
	fx->rev_diff        = clamp_f32(fx->rev_diff,        70.0f, 0.0f, 100.0f);
	fx->rev_mod         = clamp_f32(fx->rev_mod,         25.0f, 0.0f, 100.0f);
	fx->rev_eq          = clamp_f32(fx->rev_eq,          50.0f, 0.0f, 100.0f);
}

double steroid_sample_orig_duration_sec(const struct song_sample *smp)
{
	if (!smp || !smp->length || !smp->c5speed)
		return 0.0;
	return (double)smp->length / (double)smp->c5speed;
}

bool steroid_fx_is_default(const steroid_sample_fx_t *fx)
{
	if (!fx)
		return true;

	if (fx->bypass_flags != 0)
		return false;
	if (fx->echo_taps != STEROID_TAP_A)
		return false;
	if (fx->db_fms_mode != STEROID_DB_MED)
		return false;
	if (fx->pitch_semitones != 0 || fx->pitch_cents != 0)
		return false;
	if (!isfinite(fx->pitch_target_sec) || fx->pitch_target_sec > 0.0f)
		return false;
	if (fx->pitch_keep_formant || fx->pitch_wrap_loop)
		return false;

	if (!f32_near(fx->eq_low_db, 0.0f))  return false;
	if (!f32_near(fx->eq_mid_db, 0.0f))  return false;
	if (!f32_near(fx->eq_hi_db, 0.0f))   return false;

	if (!f32_near(fx->db_comp, 0.0f))    return false;
	if (!f32_near(fx->db_make_db, 0.0f)) return false;

	if (!f32_near(fx->echo_mix, 0.0f))       return false;
	if (!f32_near(fx->echo_delay_ms, 300.0f)) return false;
	if (!f32_near(fx->echo_fbk, 40.0f))      return false;
	if (!f32_near(fx->echo_spread, 25.0f))   return false;
	if (!f32_near(fx->echo_drive, 0.0f))     return false;
	if (!f32_near(fx->echo_mod, 15.0f))      return false;
	if (!f32_near(fx->echo_diff, 0.0f))      return false;
	if (!f32_near(fx->echo_eq, 50.0f))       return false;

	if (!f32_near(fx->rev_mix, 0.0f))         return false;
	if (!f32_near(fx->rev_predelay_ms, 20.0f)) return false;
	if (!f32_near(fx->rev_decay_sec, 2.5f))   return false;
	if (!f32_near(fx->rev_damp, 35.0f))       return false;
	if (!f32_near(fx->rev_shape, 50.0f))      return false;
	if (!f32_near(fx->rev_diff, 70.0f))       return false;
	if (!f32_near(fx->rev_mod, 25.0f))        return false;
	if (!f32_near(fx->rev_eq, 50.0f))         return false;

	return true;
}

bool steroid_fx_pitch_active(const struct song_sample *smp)
{
	if (!smp || !smp->data || !smp->length)
		return false;

	const steroid_sample_fx_t *fx = &smp->steroid_fx;
	if (fx->bypass_flags & STEROID_BYPASS_PITCH)
		return false;

	if (fx->pitch_semitones != 0 || fx->pitch_cents != 0 || fx->pitch_wrap_loop)
		return true;

	if (isfinite(fx->pitch_target_sec) && fx->pitch_target_sec > 0.0f &&
	    fabs((double)fx->pitch_target_sec - steroid_sample_orig_duration_sec(smp)) >= 0.0005)
		return true;

	return false;
}

bool steroid_fx_eq_active(const steroid_sample_fx_t *fx)
{
	if (!fx || (fx->bypass_flags & STEROID_BYPASS_EQ))
		return false;
	return (fabsf(fx->eq_low_db) >= 0.01f ||
	        fabsf(fx->eq_mid_db) >= 0.01f ||
	        fabsf(fx->eq_hi_db) >= 0.01f);
}

bool steroid_fx_db_active(const steroid_sample_fx_t *fx)
{
	if (!fx || (fx->bypass_flags & STEROID_BYPASS_DB))
		return false;
	return (fx->db_comp >= 0.01f || fabsf(fx->db_make_db) >= 0.01f);
}

bool steroid_fx_echo_active(const steroid_sample_fx_t *fx)
{
	if (!fx || (fx->bypass_flags & STEROID_BYPASS_ECHO))
		return false;
	return (fx->echo_mix >= 0.01f);
}

bool steroid_fx_rev_active(const steroid_sample_fx_t *fx)
{
	if (!fx || (fx->bypass_flags & STEROID_BYPASS_REV))
		return false;
	return (fx->rev_mix >= 0.01f);
}

bool steroid_fx_any_realtime_active(const steroid_sample_fx_t *fx)
{
	return steroid_fx_eq_active(fx) ||
	       steroid_fx_db_active(fx) ||
	       steroid_fx_echo_active(fx) ||
	       steroid_fx_rev_active(fx);
}

int steroid_it_write_chunk(struct disko *fp, const struct song *song, uint32_t nsmp)
{
	if (!fp || !song)
		return -1;

	uint32_t max_smp = (nsmp >= MAX_SAMPLES) ? (MAX_SAMPLES - 1) : nsmp;
	uint32_t count = 0;

	for (uint32_t i = 1; i <= max_smp; i++) {
		if (!steroid_fx_is_default(&song->samples[i].steroid_fx))
			count++;
	}

	if (count == 0)
		return 0;

	uint32_t payload_sz = 8u + count * STEROID_IT_ENTRY_SIZE;
	uint32_t total_chunk_size = STEROID_IT_HEADER_AND_FOOTER_SIZE + payload_sz;

	uint8_t hdr[20];
	memcpy(hdr + 0, "STFX", 4);
	put_u32le(hdr + 4, 1u);
	put_u32le(hdr + 8, payload_sz);
	put_u32le(hdr + 12, count);
	put_u32le(hdr + 16, STEROID_IT_ENTRY_SIZE);
	disko_write(fp, hdr, sizeof(hdr));

	for (uint32_t i = 1; i <= max_smp; i++) {
		if (steroid_fx_is_default(&song->samples[i].steroid_fx))
			continue;

		steroid_sample_fx_t fx = song->samples[i].steroid_fx;
		steroid_fx_clamp(&fx);

		uint8_t rec[STEROID_IT_ENTRY_SIZE];
		memset(rec, 0, sizeof(rec));

		put_u16le(rec + 0, (uint16_t)i);
		put_u16le(rec + 2, fx.bypass_flags);
		rec[4] = fx.echo_taps;
		rec[5] = fx.db_fms_mode;
		rec[6] = fx.pitch_keep_formant ? 1 : 0;
		rec[7] = fx.pitch_wrap_loop ? 1 : 0;
		put_u16le(rec + 8, (uint16_t)fx.pitch_semitones);
		put_u16le(rec + 10, (uint16_t)fx.pitch_cents);

		put_f32le(rec + 12, fx.pitch_target_sec);
		put_f32le(rec + 16, fx.eq_low_db);
		put_f32le(rec + 20, fx.eq_mid_db);
		put_f32le(rec + 24, fx.eq_hi_db);
		put_f32le(rec + 28, fx.db_comp);
		put_f32le(rec + 32, fx.db_make_db);
		put_f32le(rec + 36, fx.echo_mix);
		put_f32le(rec + 40, fx.echo_delay_ms);
		put_f32le(rec + 44, fx.echo_fbk);
		put_f32le(rec + 48, fx.echo_spread);
		put_f32le(rec + 52, fx.echo_drive);
		put_f32le(rec + 56, fx.echo_mod);
		put_f32le(rec + 60, fx.echo_diff);
		put_f32le(rec + 64, fx.echo_eq);
		put_f32le(rec + 68, fx.rev_mix);
		put_f32le(rec + 72, fx.rev_predelay_ms);
		put_f32le(rec + 76, fx.rev_decay_sec);
		put_f32le(rec + 80, fx.rev_damp);
		put_f32le(rec + 84, fx.rev_shape);
		put_f32le(rec + 88, fx.rev_diff);
		put_f32le(rec + 92, fx.rev_mod);
		put_f32le(rec + 96, fx.rev_eq);
		/* rec[100..103] remain 0 (reserved trailing 4-byte slot) */

		disko_write(fp, rec, sizeof(rec));
	}

	uint8_t ftr[8];
	put_u32le(ftr + 0, total_chunk_size);
	memcpy(ftr + 4, "XFTS", 4);
	disko_write(fp, ftr, sizeof(ftr));

	return fp->error ? -1 : 0;
}

int steroid_it_read_chunk(struct slurp *fp, struct song *song)
{
	if (!song)
		return 0;

	for (size_t i = 0; i < ARRAY_SIZE(song->samples); i++)
		steroid_fx_init_defaults(&song->samples[i].steroid_fx);

	if (!fp)
		return 0;

	slurp_t *sfp = (slurp_t *)(void *)fp;
	uint64_t len = slurp_length(sfp);
	if (len < STEROID_IT_MIN_CHUNK_SIZE || len > (uint64_t)INT64_MAX)
		return 0;

	int64_t saved_pos = slurp_tell(sfp);
	int result = 0;

	if (slurp_seek(sfp, (int64_t)(len - 8u), SEEK_SET) != 0)
		goto out;

	uint8_t ftr[8];
	if (slurp_read(sfp, ftr, sizeof(ftr)) != sizeof(ftr))
		goto out;

	uint32_t total_chunk_size = get_u32le(ftr + 0);
	if (memcmp(ftr + 4, "XFTS", 4) != 0)
		goto out;
	if (total_chunk_size < STEROID_IT_MIN_CHUNK_SIZE || (uint64_t)total_chunk_size > len)
		goto out;

	if (slurp_seek(sfp, (int64_t)(len - (uint64_t)total_chunk_size), SEEK_SET) != 0)
		goto out;

	uint8_t hdr[20];
	if (slurp_read(sfp, hdr, sizeof(hdr)) != sizeof(hdr))
		goto out;

	if (memcmp(hdr + 0, "STFX", 4) != 0)
		goto out;

	uint32_t version = get_u32le(hdr + 4);
	uint32_t payload_sz = get_u32le(hdr + 8);
	uint32_t count = get_u32le(hdr + 12);
	uint32_t entry_sz = get_u32le(hdr + 16);

	if (version != 1)
		goto out;
	if (payload_sz != total_chunk_size - STEROID_IT_HEADER_AND_FOOTER_SIZE)
		goto out;
	if (entry_sz < STEROID_IT_ENTRY_SIZE)
		goto out;
	if (count > MAX_SAMPLES)
		goto out;
	if ((uint64_t)8u + (uint64_t)count * (uint64_t)entry_sz > (uint64_t)payload_sz)
		goto out;

	for (uint32_t i = 0; i < count; i++) {
		uint8_t rec[STEROID_IT_ENTRY_SIZE];
		if (slurp_read(sfp, rec, sizeof(rec)) != sizeof(rec))
			goto out;

		if (entry_sz > STEROID_IT_ENTRY_SIZE) {
			uint32_t skip = entry_sz - STEROID_IT_ENTRY_SIZE;
			if (slurp_seek(sfp, (int64_t)skip, SEEK_CUR) != 0)
				goto out;
		}

		uint16_t sample_id = get_u16le(rec + 0);
		if (sample_id < 1 || sample_id >= MAX_SAMPLES)
			continue;

		steroid_sample_fx_t *fx = &song->samples[sample_id].steroid_fx;
		steroid_fx_init_defaults(fx);

		fx->bypass_flags = get_u16le(rec + 2);
		fx->echo_taps = rec[4];
		fx->db_fms_mode = rec[5];
		fx->pitch_keep_formant = (rec[6] != 0);
		fx->pitch_wrap_loop = (rec[7] != 0);
		fx->pitch_semitones = get_i16le(rec + 8);
		fx->pitch_cents = get_i16le(rec + 10);

		fx->pitch_target_sec = get_f32le(rec + 12);
		fx->eq_low_db        = get_f32le(rec + 16);
		fx->eq_mid_db        = get_f32le(rec + 20);
		fx->eq_hi_db         = get_f32le(rec + 24);
		fx->db_comp          = get_f32le(rec + 28);
		fx->db_make_db       = get_f32le(rec + 32);
		fx->echo_mix         = get_f32le(rec + 36);
		fx->echo_delay_ms    = get_f32le(rec + 40);
		fx->echo_fbk         = get_f32le(rec + 44);
		fx->echo_spread      = get_f32le(rec + 48);
		fx->echo_drive       = get_f32le(rec + 52);
		fx->echo_mod         = get_f32le(rec + 56);
		fx->echo_diff        = get_f32le(rec + 60);
		fx->echo_eq          = get_f32le(rec + 64);
		fx->rev_mix          = get_f32le(rec + 68);
		fx->rev_predelay_ms  = get_f32le(rec + 72);
		fx->rev_decay_sec    = get_f32le(rec + 76);
		fx->rev_damp         = get_f32le(rec + 80);
		fx->rev_shape        = get_f32le(rec + 84);
		fx->rev_diff         = get_f32le(rec + 88);
		fx->rev_mod          = get_f32le(rec + 92);
		fx->rev_eq           = get_f32le(rec + 96);

		steroid_fx_clamp(fx);
		fx->revision = 1;
	}

	result = 1;

out:
	if (saved_pos >= 0)
		slurp_seek(sfp, saved_pos, SEEK_SET);
	return result;
}
