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
#include "util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STEROID_MIX_SCALE     134217728.0f
#define STEROID_INV_MIX_SCALE (1.0f / 134217728.0f)

#define ECHO_AP_BUF_MAX       2048
#define REV_AP_BUF_MAX        2560
#define REV_FDN_LINES         8

typedef struct biquad_stereo {
	float b0, b1, b2, a1, a2;
	float z1[2], z2[2];
	float cached_db;
	uint32_t cached_sr;
	bool active;
} biquad_stereo_t;

typedef struct steroid_sample_dsp {
	int32_t *bus;
	uint32_t bus_cap;

	float *left_buf;
	float *right_buf;
	uint32_t float_cap;

	bool     acquired_this_block;
	bool     sleeping;
	uint32_t silent_samples;
	uint32_t echo_hold_samples;
	int      last_master_chan;
	uint32_t sample_rate;

	/* 1. EQ (3-band RBJ) */
	biquad_stereo_t eq_low;
	biquad_stereo_t eq_mid;
	biquad_stereo_t eq_hi;

	/* 2. DB (MJUC jr. Variable-Mu Compressor) */
	float db_env_fast;
	float db_env_slow;
	float db_dc_x1[2];
	float db_dc_y1[2];

	/* 3. ECHO (Valhalla Delay) */
	float   *echo_l;
	float   *echo_r;
	uint32_t echo_cap;
	uint32_t echo_wpos;
	float    echo_smoothed_delay_ms;
	bool     echo_inited;
	float    echo_lfo_phase;
	float    echo_ap_buf[2][2][ECHO_AP_BUF_MAX];
	uint32_t echo_ap_pos[2][2];
	float    echo_tilt_lp[2];

	/* 4. REV (Valhalla Reverb) */
	float   *rev_prd_l;
	float   *rev_prd_r;
	uint32_t rev_prd_cap;
	uint32_t rev_prd_wpos;
	float    rev_ap_buf[2][4][REV_AP_BUF_MAX];
	uint32_t rev_ap_pos[2][4];
	float   *rev_fdn_buf[REV_FDN_LINES];
	uint32_t rev_fdn_cap;
	uint32_t rev_fdn_wpos;
	float    rev_fdn_lp[REV_FDN_LINES];
	float    rev_lfo_phase;
	float    rev_tilt_lp[2];
	uint32_t rev_alloc_sr;
} steroid_sample_dsp_t;

struct steroid_dsp_pool {
	steroid_sample_dsp_t *slots[MAX_SAMPLES];
};

static inline float flush_denormal(float x)
{
	return (fabsf(x) < 1e-20f) ? 0.0f : x;
}

static inline float sanitize_audio(float x)
{
	if (!isfinite(x) || fabsf(x) < 1e-20f)
		return 0.0f;
	return x;
}

static inline float safe_param(float v, float lo, float hi, float defval)
{
	if (!isfinite(v))
		return defval;
	return CLAMP(v, lo, hi);
}

static void biquad_reset_state(biquad_stereo_t *bq)
{
	bq->z1[0] = bq->z1[1] = 0.0f;
	bq->z2[0] = bq->z2[1] = 0.0f;
}

static void biquad_update_low_shelf(biquad_stereo_t *bq, float db, uint32_t sr)
{
	if (fabsf(db) < 0.01f) {
		if (bq->active)
			biquad_reset_state(bq);
		bq->active    = false;
		bq->cached_db = 0.0f;
		bq->cached_sr = sr;
		return;
	}
	if (bq->active && fabsf(bq->cached_db - db) < 1e-4f && bq->cached_sr == sr)
		return;

	double fs    = (double)sr;
	double f0    = (120.0 < 0.45 * fs) ? 120.0 : 0.45 * fs;
	double S     = 0.8;
	double A     = pow(10.0, (double)db / 40.0);
	double w0    = 2.0 * M_PI * f0 / fs;
	double cw    = cos(w0);
	double sw    = sin(w0);
	double alpha = (sw * 0.5) * sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
	double sqA2  = 2.0 * sqrt(A) * alpha;

	double b0 = A * ((A + 1.0) - (A - 1.0) * cw + sqA2);
	double b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
	double b2 = A * ((A + 1.0) - (A - 1.0) * cw - sqA2);
	double a0 = (A + 1.0) + (A - 1.0) * cw + sqA2;
	double a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
	double a2 = (A + 1.0) + (A - 1.0) * cw - sqA2;
	double inv = 1.0 / a0;

	bq->b0        = (float)(b0 * inv);
	bq->b1        = (float)(b1 * inv);
	bq->b2        = (float)(b2 * inv);
	bq->a1        = (float)(a1 * inv);
	bq->a2        = (float)(a2 * inv);
	bq->cached_db = db;
	bq->cached_sr = sr;
	bq->active    = true;
}

static void biquad_update_peaking(biquad_stereo_t *bq, float db, uint32_t sr)
{
	if (fabsf(db) < 0.01f) {
		if (bq->active)
			biquad_reset_state(bq);
		bq->active    = false;
		bq->cached_db = 0.0f;
		bq->cached_sr = sr;
		return;
	}
	if (bq->active && fabsf(bq->cached_db - db) < 1e-4f && bq->cached_sr == sr)
		return;

	double fs    = (double)sr;
	double f0    = (1000.0 < 0.45 * fs) ? 1000.0 : 0.45 * fs;
	double Q     = 1.0;
	double A     = pow(10.0, (double)db / 40.0);
	double w0    = 2.0 * M_PI * f0 / fs;
	double cw    = cos(w0);
	double sw    = sin(w0);
	double alpha = sw / (2.0 * Q);

	double b0  = 1.0 + alpha * A;
	double b1  = -2.0 * cw;
	double b2  = 1.0 - alpha * A;
	double a0  = 1.0 + alpha / A;
	double a1  = -2.0 * cw;
	double a2  = 1.0 - alpha / A;
	double inv = 1.0 / a0;

	bq->b0        = (float)(b0 * inv);
	bq->b1        = (float)(b1 * inv);
	bq->b2        = (float)(b2 * inv);
	bq->a1        = (float)(a1 * inv);
	bq->a2        = (float)(a2 * inv);
	bq->cached_db = db;
	bq->cached_sr = sr;
	bq->active    = true;
}

static void biquad_update_high_shelf(biquad_stereo_t *bq, float db, uint32_t sr)
{
	if (fabsf(db) < 0.01f) {
		if (bq->active)
			biquad_reset_state(bq);
		bq->active    = false;
		bq->cached_db = 0.0f;
		bq->cached_sr = sr;
		return;
	}
	if (bq->active && fabsf(bq->cached_db - db) < 1e-4f && bq->cached_sr == sr)
		return;

	double fs    = (double)sr;
	double f0    = (6500.0 < 0.45 * fs) ? 6500.0 : 0.45 * fs;
	double S     = 0.8;
	double A     = pow(10.0, (double)db / 40.0);
	double w0    = 2.0 * M_PI * f0 / fs;
	double cw    = cos(w0);
	double sw    = sin(w0);
	double alpha = (sw * 0.5) * sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
	double sqA2  = 2.0 * sqrt(A) * alpha;

	double b0  = A * ((A + 1.0) + (A - 1.0) * cw + sqA2);
	double b1  = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
	double b2  = A * ((A + 1.0) + (A - 1.0) * cw - sqA2);
	double a0  = (A + 1.0) - (A - 1.0) * cw + sqA2;
	double a1  = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
	double a2  = (A + 1.0) - (A - 1.0) * cw - sqA2;
	double inv = 1.0 / a0;

	bq->b0        = (float)(b0 * inv);
	bq->b1        = (float)(b1 * inv);
	bq->b2        = (float)(b2 * inv);
	bq->a1        = (float)(a1 * inv);
	bq->a2        = (float)(a2 * inv);
	bq->cached_db = db;
	bq->cached_sr = sr;
	bq->active    = true;
}

static void biquad_process_stereo(biquad_stereo_t *bq, float *left, float *right, uint32_t frames)
{
	if (!bq->active)
		return;

	const float b0 = bq->b0, b1 = bq->b1, b2 = bq->b2;
	const float a1 = bq->a1, a2 = bq->a2;
	float z1l = bq->z1[0], z2l = bq->z2[0];
	float z1r = bq->z1[1], z2r = bq->z2[1];

	for (uint32_t i = 0; i < frames; i++) {
		float xl = left[i];
		float yl = b0 * xl + z1l;
		z1l = b1 * xl - a1 * yl + z2l;
		z2l = b2 * xl - a2 * yl;
		left[i] = yl;

		float xr = right[i];
		float yr = b0 * xr + z1r;
		z1r = b1 * xr - a1 * yr + z2r;
		z2r = b2 * xr - a2 * yr;
		right[i] = yr;
	}

	bq->z1[0] = flush_denormal(z1l);
	bq->z2[0] = flush_denormal(z2l);
	bq->z1[1] = flush_denormal(z1r);
	bq->z2[1] = flush_denormal(z2r);
}

static void process_eq(steroid_sample_dsp_t *slot, const steroid_sample_fx_t *fx,
	float *left, float *right, uint32_t frames, uint32_t sr)
{
	float low_db = safe_param(fx->eq_low_db, -12.0f, 12.0f, 0.0f);
	float mid_db = safe_param(fx->eq_mid_db, -12.0f, 12.0f, 0.0f);
	float hi_db  = safe_param(fx->eq_hi_db,  -12.0f, 12.0f, 0.0f);

	if ((fx->bypass_flags & STEROID_BYPASS_EQ)
		|| (fabsf(low_db) < 0.01f && fabsf(mid_db) < 0.01f && fabsf(hi_db) < 0.01f)) {
		if (slot->eq_low.active) { biquad_reset_state(&slot->eq_low); slot->eq_low.active = false; }
		if (slot->eq_mid.active) { biquad_reset_state(&slot->eq_mid); slot->eq_mid.active = false; }
		if (slot->eq_hi.active)  { biquad_reset_state(&slot->eq_hi);  slot->eq_hi.active  = false; }
		return;
	}

	biquad_update_low_shelf(&slot->eq_low, low_db, sr);
	biquad_update_peaking(&slot->eq_mid,   mid_db, sr);
	biquad_update_high_shelf(&slot->eq_hi, hi_db,  sr);

	biquad_process_stereo(&slot->eq_low, left, right, frames);
	biquad_process_stereo(&slot->eq_mid, left, right, frames);
	biquad_process_stereo(&slot->eq_hi,  left, right, frames);
}

static inline float time_coef_ms(float ms, float fs)
{
	if (ms <= 0.01f)
		return 0.0f;
	return expf(-1.0f / (0.001f * ms * fs));
}

static void process_db(steroid_sample_dsp_t *slot, const steroid_sample_fx_t *fx,
	float *left, float *right, uint32_t frames, uint32_t sr)
{
	float comp_pct = safe_param(fx->db_comp, 0.0f, 100.0f, 0.0f);
	float make_db  = safe_param(fx->db_make_db, -12.0f, 24.0f, 0.0f);

	if ((fx->bypass_flags & STEROID_BYPASS_DB)
		|| (comp_pct < 0.01f && fabsf(make_db) < 0.01f)) {
		slot->db_env_fast = 0.0f;
		slot->db_env_slow = 0.0f;
		slot->db_dc_x1[0] = slot->db_dc_x1[1] = 0.0f;
		slot->db_dc_y1[0] = slot->db_dc_y1[1] = 0.0f;
		return;
	}

	float fs        = (float)sr;
	float comp_norm = comp_pct * 0.01f;
	float make_gain = powf(10.0f, make_db / 20.0f);

	if (comp_pct < 0.01f) {
		for (uint32_t i = 0; i < frames; i++) {
			left[i]  *= make_gain;
			right[i] *= make_gain;
		}
		return;
	}

	uint8_t mode = (fx->db_fms_mode <= 2) ? fx->db_fms_mode : STEROID_DB_MED;
	float atk_ms, rel_fast_ms, rel_slow_ms;
	bool dual_stage = false;

	switch (mode) {
	case STEROID_DB_FAST:
		atk_ms      = 2.0f;
		rel_fast_ms = 60.0f;
		rel_slow_ms = 60.0f;
		break;
	case STEROID_DB_SLOW:
		atk_ms      = 35.0f;
		rel_fast_ms = 450.0f;
		rel_slow_ms = 450.0f;
		break;
	case STEROID_DB_MED:
	default:
		atk_ms      = 12.0f;
		rel_fast_ms = 120.0f;
		rel_slow_ms = 550.0f;
		dual_stage  = true;
		break;
	}

	float atk_c      = time_coef_ms(atk_ms, fs);
	float rel_fast_c = time_coef_ms(rel_fast_ms, fs);
	float rel_slow_c = time_coef_ms(rel_slow_ms, fs);
	float slow_atk_c = time_coef_ms(45.0f, fs);

	/* Variable-Mu progressive soft-knee curve */
	float thresh_db = -6.0f - 20.0f * comp_norm;
	float knee_w    = 12.0f;
	float half_knee = knee_w * 0.5f;
	float max_ratio = 1.5f + 2.5f * comp_norm;

	/* Subtle 2nd-harmonic triode warmth */
	float drv       = 1.0f + 0.45f * comp_norm;
	float bias      = 0.08f * comp_norm;
	float bias_tanh = tanhf(bias);
	float sat_norm  = 1.0f / (drv * (1.0f - bias_tanh * bias_tanh));
	float dc_r      = expf(-2.0f * (float)M_PI * 10.0f / fs);

	float env_f = slot->db_env_fast;
	float env_s = slot->db_env_slow;
	float dcx0 = slot->db_dc_x1[0], dcy0 = slot->db_dc_y1[0];
	float dcx1 = slot->db_dc_x1[1], dcy1 = slot->db_dc_y1[1];

	for (uint32_t i = 0; i < frames; i++) {
		float xl  = left[i];
		float xr  = right[i];
		float det = fmaxf(fabsf(xl), fabsf(xr));

		if (det > env_f)
			env_f += (1.0f - atk_c) * (det - env_f);
		else
			env_f = det + rel_fast_c * (env_f - det);

		float env;
		if (dual_stage) {
			if (env_f > env_s)
				env_s += (1.0f - slow_atk_c) * (env_f - env_s);
			else
				env_s *= rel_slow_c;
			env = fmaxf(env_f, 0.72f * env_s);
		} else {
			env_s = env_f;
			env   = env_f;
		}

		float env_db  = 20.0f * log10f(fmaxf(env, 1e-6f));
		float over_db = env_db - thresh_db;
		float gr_db   = 0.0f;

		if (over_db > -half_knee) {
			float prog = CLAMP(over_db / 24.0f, 0.0f, 1.0f);
			float ratio = 1.5f + (max_ratio - 1.5f) * (0.4f + 0.6f * prog);
			float slope = 1.0f - (1.0f / ratio);
			if (over_db < half_knee) {
				float x = over_db + half_knee;
				gr_db = slope * (x * x) / (2.0f * knee_w);
			} else {
				gr_db = slope * over_db;
			}
		}

		float gr_gain = powf(10.0f, -gr_db / 20.0f);

		float wl = (tanhf(xl * gr_gain * drv + bias) - bias_tanh) * sat_norm;
		float wr = (tanhf(xr * gr_gain * drv + bias) - bias_tanh) * sat_norm;

		/* Remove tiny asymmetric rectification DC */
		float yl = wl - dcx0 + dc_r * dcy0;
		dcx0 = wl;
		dcy0 = yl;

		float yr = wr - dcx1 + dc_r * dcy1;
		dcx1 = wr;
		dcy1 = yr;

		left[i]  = yl * make_gain;
		right[i] = yr * make_gain;
	}

	slot->db_env_fast = flush_denormal(env_f);
	slot->db_env_slow = flush_denormal(env_s);
	slot->db_dc_x1[0] = flush_denormal(dcx0);
	slot->db_dc_y1[0] = flush_denormal(dcy0);
	slot->db_dc_x1[1] = flush_denormal(dcx1);
	slot->db_dc_y1[1] = flush_denormal(dcy1);
}

static inline float ring_read_linear(const float *buf, uint32_t cap, uint32_t wpos, float delay_samples)
{
	float fpos = (float)wpos - delay_samples;
	while (fpos < 0.0f)
		fpos += (float)cap;
	uint32_t idx0 = (uint32_t)fpos % cap;
	uint32_t idx1 = (idx0 + 1u) % cap;
	float frac = fpos - floorf(fpos);
	return buf[idx0] + frac * (buf[idx1] - buf[idx0]);
}

static inline float apply_tilt_filter(float x, float eq_val, float *lp_state, float fs)
{
	if (fabsf(eq_val - 50.0f) < 0.5f)
		return x;

	if (eq_val < 50.0f) {
		float t  = (50.0f - eq_val) / 50.0f;
		float fc = 16000.0f * powf(500.0f / 16000.0f, t);
		float a  = expf(-2.0f * (float)M_PI * fc / fs);
		*lp_state = (1.0f - a) * x + a * (*lp_state);
		return *lp_state;
	} else {
		float t  = (eq_val - 50.0f) / 50.0f;
		float fc = 30.0f * powf(1200.0f / 30.0f, t);
		float a  = expf(-2.0f * (float)M_PI * fc / fs);
		*lp_state = (1.0f - a) * x + a * (*lp_state);
		return x - *lp_state;
	}
}

static void reset_echo_buffers(steroid_sample_dsp_t *slot)
{
	if (slot->echo_l && slot->echo_cap)
		memset(slot->echo_l, 0, (size_t)slot->echo_cap * sizeof(float));
	if (slot->echo_r && slot->echo_cap)
		memset(slot->echo_r, 0, (size_t)slot->echo_cap * sizeof(float));
	slot->echo_wpos = 0;
	slot->echo_inited = false;
	slot->echo_hold_samples = 0;
	slot->echo_lfo_phase = 0.0f;
	memset(slot->echo_ap_buf, 0, sizeof(slot->echo_ap_buf));
	memset(slot->echo_ap_pos, 0, sizeof(slot->echo_ap_pos));
	slot->echo_tilt_lp[0] = slot->echo_tilt_lp[1] = 0.0f;
}

static bool ensure_echo_buffers(steroid_sample_dsp_t *slot, uint32_t sr)
{
	uint32_t need = 2u * sr;
	if (need < 8000u)
		need = 8000u;

	if (slot->echo_l && slot->echo_r && slot->echo_cap >= need)
		return true;

	float *nl = (float *)calloc((size_t)need, sizeof(float));
	float *nr = (float *)calloc((size_t)need, sizeof(float));
	if (!nl || !nr) {
		free(nl);
		free(nr);
		return false;
	}

	free(slot->echo_l);
	free(slot->echo_r);
	slot->echo_l   = nl;
	slot->echo_r   = nr;
	slot->echo_cap = need;
	reset_echo_buffers(slot);
	return true;
}

static void process_echo(steroid_sample_dsp_t *slot, const steroid_sample_fx_t *fx,
	float *left, float *right, uint32_t frames, uint32_t sr, float input_peak)
{
	float mix_pct = safe_param(fx->echo_mix, 0.0f, 100.0f, 0.0f);
	if ((fx->bypass_flags & STEROID_BYPASS_ECHO) || mix_pct < 0.01f) {
		slot->echo_hold_samples = 0;
		return;
	}

	if (!ensure_echo_buffers(slot, sr))
		return;

	static const float tap_mult[4] = { 1.00f, 0.75f, 0.50f, 0.25f };
	static const uint32_t echo_ap_base[2][2] = {
		{ 137u, 311u },
		{ 163u, 353u },
	};

	float fs         = (float)sr;
	float target_ms  = safe_param(fx->echo_delay_ms, 10.0f, 1500.0f, 300.0f);
	float fbk        = safe_param(fx->echo_fbk, 0.0f, 95.0f, 40.0f) * 0.01f;
	float spread     = safe_param(fx->echo_spread, 0.0f, 100.0f, 25.0f) * 0.01f;
	float drive      = safe_param(fx->echo_drive, 0.0f, 100.0f, 0.0f) * 0.01f;
	float mod_norm   = safe_param(fx->echo_mod, 0.0f, 100.0f, 15.0f) * 0.01f;
	float diff_norm  = safe_param(fx->echo_diff, 0.0f, 100.0f, 0.0f) * 0.01f;
	float eq_val     = safe_param(fx->echo_eq, 0.0f, 100.0f, 50.0f);
	float mix        = mix_pct * 0.01f;
	uint8_t taps     = fx->echo_taps & 0x0Fu;

	if (!slot->echo_inited) {
		slot->echo_smoothed_delay_ms = target_ms;
		slot->echo_inited = true;
	}

	uint32_t active_taps = 0;
	for (uint32_t t = 0; t < 4u; t++) {
		if (taps & (1u << t))
			active_taps++;
	}

	float out_tap_norm = (active_taps > 0u) ? (1.0f / sqrtf((float)active_taps)) : 0.0f;
	float fbk_tap_norm = (active_taps > 0u) ? (1.0f / (float)active_taps) : 0.0f;

	float delay_smooth_c = time_coef_ms(25.0f, fs);
	float lfo_inc        = 2.0f * (float)M_PI * 0.45f / fs;
	float mod_depth_smp  = mod_norm * (0.0035f * fs);
	float ap_g           = 0.62f * diff_norm;
	bool  use_diff       = (diff_norm >= 0.01f);
	bool  use_drive      = (drive >= 0.005f);
	float drv_pre        = 1.0f + drive * 4.0f;
	float drv_inv_tanh   = use_drive ? (1.0f / tanhf(drv_pre)) : 1.0f;
	float ping           = spread * 0.50f;

	uint32_t ap_len[2][2];
	for (int c = 0; c < 2; c++) {
		for (int s = 0; s < 2; s++) {
			uint32_t len = (uint32_t)llround((double)echo_ap_base[c][s] * (double)sr / 48000.0);
			ap_len[c][s] = CLAMP(len, 4u, ECHO_AP_BUF_MAX - 1u);
		}
	}

	if (input_peak > 1e-5f && active_taps > 0u) {
		float max_delay_smp = fmaxf(target_ms, slot->echo_smoothed_delay_ms)
			* (1.0f + 0.08f * spread) * 0.001f * fs;
		uint32_t hold = (uint32_t)ceilf(max_delay_smp + 0.20f * fs);
		if (hold > slot->echo_hold_samples)
			slot->echo_hold_samples = hold;
	}

	uint32_t cap  = slot->echo_cap;
	uint32_t wpos = slot->echo_wpos;
	float sm_ms   = slot->echo_smoothed_delay_ms;
	float lfo_ph  = slot->echo_lfo_phase;
	float fb_peak = 0.0f;

	for (uint32_t i = 0; i < frames; i++) {
		float dry_l = left[i];
		float dry_r = right[i];

		sm_ms = target_ms + delay_smooth_c * (sm_ms - target_ms);
		float base_smp = sm_ms * 0.001f * fs;

		float lfo_l = sinf(lfo_ph);
		float lfo_r = sinf(lfo_ph + 1.04719755f);
		lfo_ph += lfo_inc;
		if (lfo_ph >= 2.0f * (float)M_PI)
			lfo_ph -= 2.0f * (float)M_PI;

		float sum_l = 0.0f;
		float sum_r = 0.0f;

		if (active_taps > 0u) {
			for (uint32_t t = 0; t < 4u; t++) {
				if (!(taps & (1u << t)))
					continue;
				float d_l = base_smp * tap_mult[t] * (1.0f - 0.08f * spread) + lfo_l * mod_depth_smp;
				float d_r = base_smp * tap_mult[t] * (1.0f + 0.08f * spread) + lfo_r * mod_depth_smp;
				d_l = CLAMP(d_l, 1.0f, (float)(cap - 4u));
				d_r = CLAMP(d_r, 1.0f, (float)(cap - 4u));

				sum_l += ring_read_linear(slot->echo_l, cap, wpos, d_l);
				sum_r += ring_read_linear(slot->echo_r, cap, wpos, d_r);
			}
		}

		float wet_l = sum_l * out_tap_norm;
		float wet_r = sum_r * out_tap_norm;

		if (use_diff) {
			for (int s = 0; s < 2; s++) {
				uint32_t pl = slot->echo_ap_pos[0][s] % ap_len[0][s];
				float vl = slot->echo_ap_buf[0][s][pl];
				float wl = wet_l + ap_g * vl;
				wet_l = vl - ap_g * wl;
				slot->echo_ap_buf[0][s][pl] = flush_denormal(wl);
				slot->echo_ap_pos[0][s] = (pl + 1u) % ap_len[0][s];

				uint32_t pr = slot->echo_ap_pos[1][s] % ap_len[1][s];
				float vr = slot->echo_ap_buf[1][s][pr];
				float wr = wet_r + ap_g * vr;
				wet_r = vr - ap_g * wr;
				slot->echo_ap_buf[1][s][pr] = flush_denormal(wr);
				slot->echo_ap_pos[1][s] = (pr + 1u) % ap_len[1][s];
			}
		}

		if (use_drive) {
			wet_l = tanhf(wet_l * drv_pre) * drv_inv_tanh;
			wet_r = tanhf(wet_r * drv_pre) * drv_inv_tanh;
		}

		/* Feedback signal normalized by active_taps so FBK<=95% is always stable */
		float fb_src_l = sum_l * fbk_tap_norm;
		float fb_src_r = sum_r * fbk_tap_norm;
		if (use_drive) {
			fb_src_l = tanhf(fb_src_l * drv_pre) * drv_inv_tanh;
			fb_src_r = tanhf(fb_src_r * drv_pre) * drv_inv_tanh;
		}

		fb_src_l = apply_tilt_filter(fb_src_l, eq_val, &slot->echo_tilt_lp[0], fs);
		fb_src_r = apply_tilt_filter(fb_src_r, eq_val, &slot->echo_tilt_lp[1], fs);

		float cross_l = fb_src_l * (1.0f - ping) + fb_src_r * ping;
		float cross_r = fb_src_r * (1.0f - ping) + fb_src_l * ping;
		float fbl = fbk * cross_l;
		float fbr = fbk * cross_r;
		if (fabsf(fbl) > fb_peak) fb_peak = fabsf(fbl);
		if (fabsf(fbr) > fb_peak) fb_peak = fabsf(fbr);

		slot->echo_l[wpos] = sanitize_audio(dry_l + fbl);
		slot->echo_r[wpos] = sanitize_audio(dry_r + fbr);
		wpos = (wpos + 1u) % cap;

		left[i]  = dry_l * (1.0f - mix) + wet_l * mix;
		right[i] = dry_r * (1.0f - mix) + wet_r * mix;
	}

	if (fb_peak > 1e-5f && active_taps > 0u) {
		float max_delay_smp = fmaxf(target_ms, sm_ms)
			* (1.0f + 0.08f * spread) * 0.001f * fs;
		uint32_t hold = (uint32_t)ceilf(max_delay_smp + 0.20f * fs);
		if (hold > slot->echo_hold_samples)
			slot->echo_hold_samples = hold;
	}

	slot->echo_wpos              = wpos;
	slot->echo_smoothed_delay_ms = sm_ms;
	slot->echo_lfo_phase         = lfo_ph;
	slot->echo_tilt_lp[0]        = flush_denormal(slot->echo_tilt_lp[0]);
	slot->echo_tilt_lp[1]        = flush_denormal(slot->echo_tilt_lp[1]);
}

static void reset_rev_buffers(steroid_sample_dsp_t *slot)
{
	if (slot->rev_prd_l && slot->rev_prd_cap)
		memset(slot->rev_prd_l, 0, (size_t)slot->rev_prd_cap * sizeof(float));
	if (slot->rev_prd_r && slot->rev_prd_cap)
		memset(slot->rev_prd_r, 0, (size_t)slot->rev_prd_cap * sizeof(float));
	slot->rev_prd_wpos = 0;

	memset(slot->rev_ap_buf, 0, sizeof(slot->rev_ap_buf));
	memset(slot->rev_ap_pos, 0, sizeof(slot->rev_ap_pos));

	for (int k = 0; k < REV_FDN_LINES; k++) {
		if (slot->rev_fdn_buf[k] && slot->rev_fdn_cap)
			memset(slot->rev_fdn_buf[k], 0, (size_t)slot->rev_fdn_cap * sizeof(float));
		slot->rev_fdn_lp[k] = 0.0f;
	}
	slot->rev_fdn_wpos    = 0;
	slot->rev_lfo_phase   = 0.0f;
	slot->rev_tilt_lp[0]  = 0.0f;
	slot->rev_tilt_lp[1]  = 0.0f;
}

static bool ensure_rev_buffers(steroid_sample_dsp_t *slot, uint32_t sr)
{
	uint32_t need_prd = (uint32_t)ceil((double)sr * 0.25) + 16u;
	uint32_t need_fdn = (uint32_t)ceil((double)sr * 0.14) + 16u;

	if (slot->rev_prd_l && slot->rev_prd_r && slot->rev_prd_cap >= need_prd
		&& slot->rev_fdn_buf[0] && slot->rev_fdn_cap >= need_fdn)
		return true;

	float *n_prdl = (float *)calloc((size_t)need_prd, sizeof(float));
	float *n_prdr = (float *)calloc((size_t)need_prd, sizeof(float));
	float *n_fdn[REV_FDN_LINES] = { NULL };
	bool ok = (n_prdl != NULL && n_prdr != NULL);

	for (int k = 0; k < REV_FDN_LINES && ok; k++) {
		n_fdn[k] = (float *)calloc((size_t)need_fdn, sizeof(float));
		if (!n_fdn[k])
			ok = false;
	}

	if (!ok) {
		free(n_prdl);
		free(n_prdr);
		for (int k = 0; k < REV_FDN_LINES; k++)
			free(n_fdn[k]);
		return false;
	}

	free(slot->rev_prd_l);
	free(slot->rev_prd_r);
	for (int k = 0; k < REV_FDN_LINES; k++) {
		free(slot->rev_fdn_buf[k]);
		slot->rev_fdn_buf[k] = n_fdn[k];
	}

	slot->rev_prd_l    = n_prdl;
	slot->rev_prd_r    = n_prdr;
	slot->rev_prd_cap  = need_prd;
	slot->rev_fdn_cap  = need_fdn;
	slot->rev_alloc_sr = sr;
	reset_rev_buffers(slot);
	return true;
}

static void process_reverb(steroid_sample_dsp_t *slot, const steroid_sample_fx_t *fx,
	float *left, float *right, uint32_t frames, uint32_t sr)
{
	float mix_pct = safe_param(fx->rev_mix, 0.0f, 100.0f, 0.0f);
	if ((fx->bypass_flags & STEROID_BYPASS_REV) || mix_pct < 0.01f)
		return;

	if (!ensure_rev_buffers(slot, sr))
		return;

	static const uint32_t rev_ap_base[2][4] = {
		{ 142u, 197u, 379u, 541u },
		{ 157u, 223u, 409u, 577u },
	};
	static const float fdn_base_ms[REV_FDN_LINES] = {
		29.3f, 34.7f, 41.9f, 48.7f, 56.3f, 64.1f, 71.9f, 79.7f
	};

	float fs         = (float)sr;
	float prd_ms     = safe_param(fx->rev_predelay_ms, 0.0f, 200.0f, 20.0f);
	float decay_sec  = safe_param(fx->rev_decay_sec, 0.2f, 12.0f, 2.5f);
	float damp_norm  = safe_param(fx->rev_damp, 0.0f, 100.0f, 35.0f) * 0.01f;
	float shape_norm = safe_param(fx->rev_shape, 0.0f, 100.0f, 50.0f) * 0.01f;
	float diff_norm  = safe_param(fx->rev_diff, 0.0f, 100.0f, 70.0f) * 0.01f;
	float mod_norm   = safe_param(fx->rev_mod, 0.0f, 100.0f, 25.0f) * 0.01f;
	float eq_val     = safe_param(fx->rev_eq, 0.0f, 100.0f, 50.0f);
	float mix        = mix_pct * 0.01f;

	float prd_smp    = CLAMP(prd_ms * 0.001f * fs, 0.0f, (float)(slot->rev_prd_cap - 4u));
	float ap_g       = 0.65f * diff_norm;
	bool  use_ap     = (diff_norm >= 0.005f);

	uint32_t ap_len[2][4];
	for (int c = 0; c < 2; c++) {
		for (int s = 0; s < 4; s++) {
			uint32_t len = (uint32_t)llround((double)rev_ap_base[c][s] * (double)sr / 48000.0);
			ap_len[c][s] = CLAMP(len, 4u, REV_AP_BUF_MAX - 1u);
		}
	}

	float shape_scale   = 0.5f + 1.0f * shape_norm; /* 0.5x .. 1.5x */
	float mod_depth_smp = mod_norm * (0.0018f * fs);
	float lfo_inc       = 2.0f * (float)M_PI * 0.60f / fs;

	float damp_fc = 18000.0f * powf(1200.0f / 18000.0f, damp_norm);
	float damp_a  = expf(-2.0f * (float)M_PI * damp_fc / fs);

	float fdn_delay[REV_FDN_LINES];
	float fdn_gain[REV_FDN_LINES];
	for (int k = 0; k < REV_FDN_LINES; k++) {
		float d = fdn_base_ms[k] * shape_scale * 0.001f * fs;
		d = CLAMP(d, 4.0f, (float)(slot->rev_fdn_cap - 8u));
		fdn_delay[k] = d;
		/* Exact RT60 decay gain: g_k = 10^(-3 * d_k / (RT60 * fs)) */
		float g = powf(10.0f, -3.0f * d / (decay_sec * fs));
		fdn_gain[k] = CLAMP(g, 0.0f, 0.9995f);
	}

	uint32_t prd_cap  = slot->rev_prd_cap;
	uint32_t prd_wpos = slot->rev_prd_wpos;
	uint32_t fdn_cap  = slot->rev_fdn_cap;
	uint32_t fdn_wpos = slot->rev_fdn_wpos;
	float    lfo_ph   = slot->rev_lfo_phase;

	for (uint32_t i = 0; i < frames; i++) {
		float dry_l = left[i];
		float dry_r = right[i];

		/* 1. Stereo predelay */
		slot->rev_prd_l[prd_wpos] = sanitize_audio(dry_l);
		slot->rev_prd_r[prd_wpos] = sanitize_audio(dry_r);

		float x_l = (prd_smp < 1.0f)
			? dry_l
			: ring_read_linear(slot->rev_prd_l, prd_cap, prd_wpos, prd_smp);
		float x_r = (prd_smp < 1.0f)
			? dry_r
			: ring_read_linear(slot->rev_prd_r, prd_cap, prd_wpos, prd_smp);
		prd_wpos = (prd_wpos + 1u) % prd_cap;

		/* 2. 4 input allpass diffusers per channel */
		if (use_ap) {
			for (int s = 0; s < 4; s++) {
				uint32_t pl = slot->rev_ap_pos[0][s] % ap_len[0][s];
				float vl = slot->rev_ap_buf[0][s][pl];
				float wl = x_l + ap_g * vl;
				x_l = vl - ap_g * wl;
				slot->rev_ap_buf[0][s][pl] = flush_denormal(wl);
				slot->rev_ap_pos[0][s] = (pl + 1u) % ap_len[0][s];

				uint32_t pr = slot->rev_ap_pos[1][s] % ap_len[1][s];
				float vr = slot->rev_ap_buf[1][s][pr];
				float wr = x_r + ap_g * vr;
				x_r = vr - ap_g * wr;
				slot->rev_ap_buf[1][s][pr] = flush_denormal(wr);
				slot->rev_ap_pos[1][s] = (pr + 1u) % ap_len[1][s];
			}
		}

		/* 3. 8-line Hadamard FDN with quadrature LFO modulation & damping */
		float d_out[REV_FDN_LINES];
		for (int k = 0; k < REV_FDN_LINES; k++) {
			float mod_smp = sinf(lfo_ph + (float)k * ((float)M_PI * 0.25f)) * mod_depth_smp;
			float d = CLAMP(fdn_delay[k] + mod_smp, 2.0f, (float)(fdn_cap - 4u));
			float raw = ring_read_linear(slot->rev_fdn_buf[k], fdn_cap, fdn_wpos, d);
			slot->rev_fdn_lp[k] = flush_denormal((1.0f - damp_a) * raw + damp_a * slot->rev_fdn_lp[k]);
			d_out[k] = slot->rev_fdn_lp[k] * fdn_gain[k];
		}

		lfo_ph += lfo_inc;
		if (lfo_ph >= 2.0f * (float)M_PI)
			lfo_ph -= 2.0f * (float)M_PI;

		/* Fast 8-point Walsh-Hadamard orthogonal transform (scaled by 1/sqrt(8)) */
		float a0 = d_out[0] + d_out[1], a1 = d_out[0] - d_out[1];
		float a2 = d_out[2] + d_out[3], a3 = d_out[2] - d_out[3];
		float a4 = d_out[4] + d_out[5], a5 = d_out[4] - d_out[5];
		float a6 = d_out[6] + d_out[7], a7 = d_out[6] - d_out[7];

		float b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3;
		float b4 = a4 + a6, b5 = a5 + a7, b6 = a4 - a6, b7 = a5 - a7;

		const float inv_sqrt8 = 0.35355339f;
		float h[REV_FDN_LINES];
		h[0] = (b0 + b4) * inv_sqrt8;
		h[1] = (b1 + b5) * inv_sqrt8;
		h[2] = (b2 + b6) * inv_sqrt8;
		h[3] = (b3 + b7) * inv_sqrt8;
		h[4] = (b0 - b4) * inv_sqrt8;
		h[5] = (b1 - b5) * inv_sqrt8;
		h[6] = (b2 - b6) * inv_sqrt8;
		h[7] = (b3 - b7) * inv_sqrt8;

		float inj_l = x_l * 0.5f;
		float inj_r = x_r * 0.5f;
		slot->rev_fdn_buf[0][fdn_wpos] = sanitize_audio(h[0] + inj_l);
		slot->rev_fdn_buf[1][fdn_wpos] = sanitize_audio(h[1] + inj_r);
		slot->rev_fdn_buf[2][fdn_wpos] = sanitize_audio(h[2] + inj_l);
		slot->rev_fdn_buf[3][fdn_wpos] = sanitize_audio(h[3] + inj_r);
		slot->rev_fdn_buf[4][fdn_wpos] = sanitize_audio(h[4] + inj_l);
		slot->rev_fdn_buf[5][fdn_wpos] = sanitize_audio(h[5] + inj_r);
		slot->rev_fdn_buf[6][fdn_wpos] = sanitize_audio(h[6] + inj_l);
		slot->rev_fdn_buf[7][fdn_wpos] = sanitize_audio(h[7] + inj_r);
		fdn_wpos = (fdn_wpos + 1u) % fdn_cap;

		/* Orthogonal stereo readout */
		float wet_l = (d_out[0] - d_out[1] + d_out[2] - d_out[3]
		             + d_out[4] - d_out[5] + d_out[6] - d_out[7]) * inv_sqrt8;
		float wet_r = (d_out[0] + d_out[1] - d_out[2] - d_out[3]
		             + d_out[4] + d_out[5] - d_out[6] - d_out[7]) * inv_sqrt8;

		/* 4. Post tilt/cut EQ */
		wet_l = apply_tilt_filter(wet_l, eq_val, &slot->rev_tilt_lp[0], fs);
		wet_r = apply_tilt_filter(wet_r, eq_val, &slot->rev_tilt_lp[1], fs);

		left[i]  = dry_l * (1.0f - mix) + wet_l * mix;
		right[i] = dry_r * (1.0f - mix) + wet_r * mix;
	}

	slot->rev_prd_wpos   = prd_wpos;
	slot->rev_fdn_wpos   = fdn_wpos;
	slot->rev_lfo_phase  = lfo_ph;
	slot->rev_tilt_lp[0] = flush_denormal(slot->rev_tilt_lp[0]);
	slot->rev_tilt_lp[1] = flush_denormal(slot->rev_tilt_lp[1]);
}

static void reset_slot_state(steroid_sample_dsp_t *slot)
{
	if (!slot)
		return;

	if (slot->bus && slot->bus_cap)
		memset(slot->bus, 0, (size_t)slot->bus_cap * 2u * sizeof(int32_t));
	if (slot->left_buf && slot->float_cap)
		memset(slot->left_buf, 0, (size_t)slot->float_cap * sizeof(float));
	if (slot->right_buf && slot->float_cap)
		memset(slot->right_buf, 0, (size_t)slot->float_cap * sizeof(float));

	biquad_reset_state(&slot->eq_low);
	biquad_reset_state(&slot->eq_mid);
	biquad_reset_state(&slot->eq_hi);
	slot->eq_low.active = slot->eq_mid.active = slot->eq_hi.active = false;

	slot->db_env_fast = 0.0f;
	slot->db_env_slow = 0.0f;
	slot->db_dc_x1[0] = slot->db_dc_x1[1] = 0.0f;
	slot->db_dc_y1[0] = slot->db_dc_y1[1] = 0.0f;

	reset_echo_buffers(slot);
	reset_rev_buffers(slot);

	slot->acquired_this_block = false;
	slot->sleeping            = true;
	slot->silent_samples      = 0;
	slot->echo_hold_samples   = 0;
}

static void destroy_slot(steroid_sample_dsp_t *slot)
{
	if (!slot)
		return;
	free(slot->bus);
	free(slot->left_buf);
	free(slot->right_buf);
	free(slot->echo_l);
	free(slot->echo_r);
	free(slot->rev_prd_l);
	free(slot->rev_prd_r);
	for (int k = 0; k < REV_FDN_LINES; k++)
		free(slot->rev_fdn_buf[k]);
	free(slot);
}

static steroid_sample_dsp_t *get_or_create_slot(struct steroid_dsp_pool *pool, uint32_t sample_id)
{
	if (!pool || sample_id == 0 || sample_id >= MAX_SAMPLES)
		return NULL;
	if (!pool->slots[sample_id]) {
		steroid_sample_dsp_t *slot = (steroid_sample_dsp_t *)calloc(1, sizeof(steroid_sample_dsp_t));
		if (!slot)
			return NULL;
		slot->sleeping         = true;
		slot->last_master_chan = -1;
		slot->sample_rate      = 44100;
		pool->slots[sample_id] = slot;
	}
	return pool->slots[sample_id];
}

static void process_chain_strict(steroid_sample_dsp_t *slot, const steroid_sample_fx_t *fx,
	float *left, float *right, uint32_t frames, uint32_t sr)
{
	if (!slot || !fx || !left || !right || frames == 0)
		return;

	sr = CLAMP(sr, 4000u, 192000u);
	slot->sample_rate = sr;

	float input_peak = 0.0f;
	for (uint32_t i = 0; i < frames; i++) {
		float al = fabsf(sanitize_audio(left[i]));
		float ar = fabsf(sanitize_audio(right[i]));
		left[i]  = sanitize_audio(left[i]);
		right[i] = sanitize_audio(right[i]);
		if (al > input_peak) input_peak = al;
		if (ar > input_peak) input_peak = ar;
	}

	/* Strict processing order: EQ -> DB -> ECHO -> REV */
	process_eq(slot, fx, left, right, frames, sr);
	process_db(slot, fx, left, right, frames, sr);

	float post_db_peak = 0.0f;
	for (uint32_t i = 0; i < frames; i++) {
		float al = fabsf(left[i]);
		float ar = fabsf(right[i]);
		if (al > post_db_peak) post_db_peak = al;
		if (ar > post_db_peak) post_db_peak = ar;
	}

	process_echo(slot, fx, left, right, frames, sr, fmaxf(input_peak, post_db_peak));
	process_reverb(slot, fx, left, right, frames, sr);

	for (uint32_t i = 0; i < frames; i++) {
		left[i]  = sanitize_audio(left[i]);
		right[i] = sanitize_audio(right[i]);
	}
}

struct steroid_dsp_pool *steroid_dsp_pool_create(void)
{
	return (struct steroid_dsp_pool *)calloc(1, sizeof(struct steroid_dsp_pool));
}

void steroid_dsp_pool_destroy(struct steroid_dsp_pool *pool)
{
	if (!pool)
		return;
	for (uint32_t i = 0; i < MAX_SAMPLES; i++) {
		if (pool->slots[i]) {
			destroy_slot(pool->slots[i]);
			pool->slots[i] = NULL;
		}
	}
	free(pool);
}

void steroid_dsp_pool_reset(struct steroid_dsp_pool *pool)
{
	if (!pool)
		return;
	for (uint32_t i = 0; i < MAX_SAMPLES; i++) {
		if (pool->slots[i])
			reset_slot_state(pool->slots[i]);
	}
}

void steroid_dsp_pool_reset_sample(struct steroid_dsp_pool *pool, uint32_t sample_id)
{
	if (!pool || sample_id == 0 || sample_id >= MAX_SAMPLES)
		return;
	if (pool->slots[sample_id])
		reset_slot_state(pool->slots[sample_id]);
}

int32_t *steroid_dsp_acquire_bus(struct steroid_dsp_pool *pool, uint32_t sample_id,
	uint32_t count, int master_chan)
{
	if (!pool || sample_id == 0 || sample_id >= MAX_SAMPLES || count == 0)
		return NULL;

	steroid_sample_dsp_t *slot = get_or_create_slot(pool, sample_id);
	if (!slot)
		return NULL;

	uint32_t need = (count > MIXBUFFERSIZE) ? count : (uint32_t)MIXBUFFERSIZE;
	if (slot->bus_cap < need || !slot->bus) {
		int32_t *nb = (int32_t *)calloc((size_t)need * 2u, sizeof(int32_t));
		if (!nb)
			return NULL;
		free(slot->bus);
		slot->bus     = nb;
		slot->bus_cap = need;
	}
	if (slot->float_cap < need || !slot->left_buf || !slot->right_buf) {
		float *nl = (float *)calloc((size_t)need, sizeof(float));
		float *nr = (float *)calloc((size_t)need, sizeof(float));
		if (!nl || !nr) {
			free(nl);
			free(nr);
			return NULL;
		}
		free(slot->left_buf);
		free(slot->right_buf);
		slot->left_buf  = nl;
		slot->right_buf = nr;
		slot->float_cap = need;
	}

	if (!slot->acquired_this_block) {
		memset(slot->bus, 0, (size_t)count * 2u * sizeof(int32_t));
		slot->acquired_this_block = true;
	}

	slot->sleeping       = false;
	slot->silent_samples = 0;
	if (master_chan >= 0 && master_chan < MAX_CHANNELS)
		slot->last_master_chan = master_chan;

	return slot->bus;
}

void steroid_dsp_process_and_mix(struct song *csf, uint32_t count)
{
	if (!csf || !csf->steroid_dsp || count == 0)
		return;

	struct steroid_dsp_pool *pool = csf->steroid_dsp;
	uint32_t sr = csf->mix_frequency ? CLAMP(csf->mix_frequency, 4000u, 192000u) : 44100u;
	uint32_t sleep_thresh = (uint32_t)(0.15f * (float)sr);
	if (sleep_thresh < 1u)
		sleep_thresh = 1u;

	for (uint32_t sid = 1; sid < MAX_SAMPLES; sid++) {
		steroid_sample_dsp_t *slot = pool->slots[sid];
		if (!slot)
			continue;

		const steroid_sample_fx_t *fx = &csf->samples[sid].steroid_fx;
		bool echo_on = !(fx->bypass_flags & STEROID_BYPASS_ECHO) && (fx->echo_mix >= 0.01f);
		bool rev_on  = !(fx->bypass_flags & STEROID_BYPASS_REV)  && (fx->rev_mix >= 0.01f);
		bool tail_capable = echo_on || rev_on;

		if (!slot->acquired_this_block && (slot->sleeping || !tail_capable)) {
			slot->sleeping = true;
			continue;
		}

		/* Ensure float scratch buffers exist even if tail-draining after reset */
		uint32_t need = (count > MIXBUFFERSIZE) ? count : (uint32_t)MIXBUFFERSIZE;
		if (slot->float_cap < need || !slot->left_buf || !slot->right_buf) {
			float *nl = (float *)calloc((size_t)need, sizeof(float));
			float *nr = (float *)calloc((size_t)need, sizeof(float));
			if (!nl || !nr) {
				free(nl);
				free(nr);
				slot->acquired_this_block = false;
				continue;
			}
			free(slot->left_buf);
			free(slot->right_buf);
			slot->left_buf  = nl;
			slot->right_buf = nr;
			slot->float_cap = need;
		}

		float *left  = slot->left_buf;
		float *right = slot->right_buf;

		if (slot->acquired_this_block && slot->bus) {
			for (uint32_t i = 0; i < count; i++) {
				left[i]  = (float)slot->bus[2u * i + 0u] * STEROID_INV_MIX_SCALE;
				right[i] = (float)slot->bus[2u * i + 1u] * STEROID_INV_MIX_SCALE;
			}
		} else {
			memset(left,  0, (size_t)count * sizeof(float));
			memset(right, 0, (size_t)count * sizeof(float));
		}

		process_chain_strict(slot, fx, left, right, count, sr);

		float peak = 0.0f;
		for (uint32_t i = 0; i < count; i++) {
			float al = fabsf(left[i]);
			float ar = fabsf(right[i]);
			if (al > peak) peak = al;
			if (ar > peak) peak = ar;
		}

		int32_t *target = csf->mix_buffer;
		if (csf->multi_write) {
			int ch = slot->last_master_chan;
			if (ch < 0 || ch >= MAX_CHANNELS)
				ch = 0;
			target = csf->multi_write[ch].buffer;
			if (slot->acquired_this_block || peak > 1e-5f)
				csf->multi_write[ch].used = 1;
		}

		for (uint32_t i = 0; i < count; i++) {
			double dl = (double)left[i]  * (double)STEROID_MIX_SCALE;
			double dr = (double)right[i] * (double)STEROID_MIX_SCALE;
			int64_t sl = (int64_t)target[2u * i + 0u] + llround(dl);
			int64_t sr_val = (int64_t)target[2u * i + 1u] + llround(dr);
			target[2u * i + 0u] = (int32_t)CLAMP(sl, (int64_t)INT32_MIN, (int64_t)INT32_MAX);
			target[2u * i + 1u] = (int32_t)CLAMP(sr_val, (int64_t)INT32_MIN, (int64_t)INT32_MAX);
		}

		/* Auto-sleep tail tracking */
		if (slot->echo_hold_samples > 0u) {
			if (slot->echo_hold_samples > count)
				slot->echo_hold_samples -= count;
			else
				slot->echo_hold_samples = 0u;
		}

		if (!tail_capable) {
			slot->sleeping       = true;
			slot->silent_samples = 0;
		} else if (peak > 1e-5f || slot->acquired_this_block) {
			slot->sleeping       = false;
			slot->silent_samples = 0;
		} else if (slot->echo_hold_samples == 0u) {
			slot->silent_samples += count;
			if (slot->silent_samples >= sleep_thresh)
				slot->sleeping = true;
		}

		slot->acquired_this_block = false;
	}
}

bool steroid_dsp_has_active_tails(const struct steroid_dsp_pool *pool)
{
	if (!pool)
		return false;
	for (uint32_t i = 1; i < MAX_SAMPLES; i++) {
		if (pool->slots[i] && !pool->slots[i]->sleeping)
			return true;
	}
	return false;
}

void steroid_dsp_process_block_direct(struct steroid_dsp_pool *pool, uint32_t sample_id,
	const steroid_sample_fx_t *fx, float *left, float *right,
	uint32_t frames, uint32_t sample_rate)
{
	if (!pool || !fx || !left || !right || frames == 0)
		return;
	steroid_sample_dsp_t *slot = get_or_create_slot(pool, sample_id);
	if (!slot)
		return;
	process_chain_strict(slot, fx, left, right, frames, sample_rate);
}
