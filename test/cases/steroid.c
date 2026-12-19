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

#include "test.h"
#include "test-assertions.h"
#include "test-tempfile.h"

#include "headers.h"
#include "config.h"
#include "disko.h"
#include "dmoz.h"
#include "fmt.h"
#include "fonts.h"
#include "it.h"
#include "keyboard.h"
#include "mem.h"
#include "page.h"
#include "palettes.h"
#include "player/sndfile.h"
#include "slurp.h"
#include "song.h"
#include "steroid.h"
#include "steroid_dsp.h"
#include "steroid_ui.h"
#include "str.h"
#include "util.h"
#include "vgamem.h"
#include "video.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SCHISM_WIN32
# include <direct.h>
# define test_rmdir _rmdir
#else
# include <unistd.h>
# define test_rmdir rmdir
#endif

#ifndef M_PI
# define M_PI 3.14159265358979323846
#endif

#define STEROID_PREVIEW_PNG_PATH \
	"/home/antigravity/.gemini/jetski/brain/v1/default/jetski_remote_agents_3p_devbox/1ece74b4-9215-4419-ad1b-ea21d9f3053f/steroid_f3_preview.png"

/* --------------------------------------------------------------------- */
/* Helpers */

static int make_mono16_sample(song_sample_t *smp, uint32_t frames, uint32_t sr, double freq_hz)
{
	int16_t *pcm = (int16_t *)csf_allocate_sample(frames * sizeof(int16_t));
	if (!pcm)
		return 0;

	for (uint32_t i = 0; i < frames; i++) {
		double t = (double)i / (double)sr;
		double val = 0.65 * sin(2.0 * M_PI * freq_hz * t)
			+ 0.25 * sin(2.0 * M_PI * (freq_hz * 2.0) * t);
		pcm[i] = (int16_t)llround(val * 32000.0);
	}

	if (smp->data)
		csf_free_sample(smp->data);

	smp->data = (signed char *)pcm;
	smp->length = frames;
	smp->c5speed = sr;
	smp->flags = CHN_16BIT;
	smp->volume = 64 * 4;
	smp->global_volume = 64;
	smp->panning = 128;
	smp->loop_start = 0;
	smp->loop_end = 0;
	smp->sustain_start = 0;
	smp->sustain_end = 0;
	steroid_fx_init_defaults(&smp->steroid_fx);
	return 1;
}

static int fx_float_near(float a, float b)
{
	return isfinite(a) && fabsf(a - b) <= 1e-4f;
}

static int fx_equal(const steroid_sample_fx_t *a, const steroid_sample_fx_t *b)
{
	if (a->bypass_flags != b->bypass_flags) return 0;
	if (a->echo_taps != b->echo_taps) return 0;
	if (a->db_fms_mode != b->db_fms_mode) return 0;
	if (a->pitch_semitones != b->pitch_semitones) return 0;
	if (a->pitch_cents != b->pitch_cents) return 0;
	if (!fx_float_near(a->pitch_target_sec, b->pitch_target_sec)) return 0;
	if (!!a->pitch_keep_formant != !!b->pitch_keep_formant) return 0;
	if (!!a->pitch_wrap_loop != !!b->pitch_wrap_loop) return 0;

	if (!fx_float_near(a->eq_low_db, b->eq_low_db)) return 0;
	if (!fx_float_near(a->eq_mid_db, b->eq_mid_db)) return 0;
	if (!fx_float_near(a->eq_hi_db, b->eq_hi_db)) return 0;

	if (!fx_float_near(a->db_comp, b->db_comp)) return 0;
	if (!fx_float_near(a->db_make_db, b->db_make_db)) return 0;

	if (!fx_float_near(a->echo_mix, b->echo_mix)) return 0;
	if (!fx_float_near(a->echo_delay_ms, b->echo_delay_ms)) return 0;
	if (!fx_float_near(a->echo_fbk, b->echo_fbk)) return 0;
	if (!fx_float_near(a->echo_spread, b->echo_spread)) return 0;
	if (!fx_float_near(a->echo_drive, b->echo_drive)) return 0;
	if (!fx_float_near(a->echo_mod, b->echo_mod)) return 0;
	if (!fx_float_near(a->echo_diff, b->echo_diff)) return 0;
	if (!fx_float_near(a->echo_eq, b->echo_eq)) return 0;

	if (!fx_float_near(a->rev_mix, b->rev_mix)) return 0;
	if (!fx_float_near(a->rev_predelay_ms, b->rev_predelay_ms)) return 0;
	if (!fx_float_near(a->rev_decay_sec, b->rev_decay_sec)) return 0;
	if (!fx_float_near(a->rev_damp, b->rev_damp)) return 0;
	if (!fx_float_near(a->rev_shape, b->rev_shape)) return 0;
	if (!fx_float_near(a->rev_diff, b->rev_diff)) return 0;
	if (!fx_float_near(a->rev_mod, b->rev_mod)) return 0;
	if (!fx_float_near(a->rev_eq, b->rev_eq)) return 0;

	return 1;
}

static int read_entire_file(const char *path, uint8_t **out_buf, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return 0;
	}
	long sz = ftell(f);
	if (sz < 0) {
		fclose(f);
		return 0;
	}
	rewind(f);
	uint8_t *buf = (uint8_t *)malloc((size_t)(sz > 0 ? sz : 1));
	if (!buf) {
		fclose(f);
		return 0;
	}
	size_t got = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	if (got != (size_t)sz) {
		free(buf);
		return 0;
	}
	*out_buf = buf;
	*out_len = (size_t)sz;
	return 1;
}

static double calc_rms(const float *buf, uint32_t start, uint32_t end)
{
	double acc = 0.0;
	if (end <= start)
		return 0.0;
	for (uint32_t i = start; i < end; i++)
		acc += (double)buf[i] * (double)buf[i];
	return sqrt(acc / (double)(end - start));
}

static const char *find_demo_it_path(void)
{
	static const char *const candidates[] = {
		"demos/steroid_demo.it",
		"../schismtracker-stretch/demos/steroid_demo.it",
		"/home/antigravity/schismtracker-stretch/demos/steroid_demo.it",
	};
	for (size_t i = 0; i < ARRAY_SIZE(candidates); i++) {
		FILE *f = fopen(candidates[i], "rb");
		if (f) {
			fclose(f);
			return candidates[i];
		}
	}
	return NULL;
}

/* Minimal self-contained uncompressed (stored DEFLATE) PNG writer */
static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)((v >> 24) & 0xFF);
	p[1] = (uint8_t)((v >> 16) & 0xFF);
	p[2] = (uint8_t)((v >> 8) & 0xFF);
	p[3] = (uint8_t)(v & 0xFF);
}

static uint32_t png_crc32(const uint8_t *data, size_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
	}
	return ~crc;
}

static int write_png_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len)
{
	uint8_t hdr[8];
	put_be32(hdr, len);
	memcpy(hdr + 4, type, 4);

	uint32_t crc = 0xFFFFFFFFu;
	for (int i = 0; i < 4; i++) {
		crc ^= (uint8_t)type[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
	}
	for (uint32_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (int b = 0; b < 8; b++)
			crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
	}
	crc = ~crc;
	(void)png_crc32;

	uint8_t cbuf[4];
	put_be32(cbuf, crc);

	if (fwrite(hdr, 1, 8, f) != 8) return 0;
	if (len > 0 && fwrite(data, 1, len, f) != len) return 0;
	if (fwrite(cbuf, 1, 4, f) != 4) return 0;
	return 1;
}

static int write_rgb24_png(const char *path, int w, int h, const uint8_t *rgb)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return 0;

	static const uint8_t png_sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	if (fwrite(png_sig, 1, 8, f) != 8) {
		fclose(f);
		return 0;
	}

	uint8_t ihdr[13];
	put_be32(ihdr + 0, (uint32_t)w);
	put_be32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;  /* bit depth */
	ihdr[9] = 2;  /* RGB */
	ihdr[10] = 0; /* compression */
	ihdr[11] = 0; /* filter */
	ihdr[12] = 0; /* interlace */
	if (!write_png_chunk(f, "IHDR", ihdr, 13)) {
		fclose(f);
		return 0;
	}

	size_t stride = (size_t)w * 3u;
	size_t raw_len = (size_t)h * (1u + stride);
	uint8_t *raw = (uint8_t *)malloc(raw_len);
	if (!raw) {
		fclose(f);
		return 0;
	}

	uint32_t s1 = 1u, s2 = 0u;
	for (int y = 0; y < h; y++) {
		uint8_t *dst = raw + (size_t)y * (1u + stride);
		const uint8_t *src = rgb + (size_t)y * stride;
		dst[0] = 0; /* filter none */
		memcpy(dst + 1, src, stride);
		for (size_t k = 0; k < 1u + stride; k++) {
			s1 = (s1 + dst[k]) % 65521u;
			s2 = (s2 + s1) % 65521u;
		}
	}
	uint32_t adler = (s2 << 16) | s1;

	size_t nblocks = (raw_len + 65534u) / 65535u;
	size_t zlen = 2u + nblocks * 5u + raw_len + 4u;
	uint8_t *zbuf = (uint8_t *)malloc(zlen);
	if (!zbuf) {
		free(raw);
		fclose(f);
		return 0;
	}

	size_t zp = 0;
	zbuf[zp++] = 0x78;
	zbuf[zp++] = 0x01;
	size_t rem = raw_len;
	size_t roff = 0;
	while (rem > 0) {
		uint16_t blen = (rem > 65535u) ? 65535u : (uint16_t)rem;
		uint16_t nlen = (uint16_t)(~blen);
		uint8_t bfinal = (rem <= 65535u) ? 1 : 0;
		zbuf[zp++] = bfinal;
		zbuf[zp++] = (uint8_t)(blen & 0xFF);
		zbuf[zp++] = (uint8_t)((blen >> 8) & 0xFF);
		zbuf[zp++] = (uint8_t)(nlen & 0xFF);
		zbuf[zp++] = (uint8_t)((nlen >> 8) & 0xFF);
		memcpy(zbuf + zp, raw + roff, blen);
		zp += blen;
		roff += blen;
		rem -= blen;
	}
	put_be32(zbuf + zp, adler);
	zp += 4;

	int ok = write_png_chunk(f, "IDAT", zbuf, (uint32_t)zp);
	free(zbuf);
	free(raw);
	if (ok)
		ok = write_png_chunk(f, "IEND", NULL, 0);

	fclose(f);
	return ok;
}

static uint32_t g_preview_pal[256];
static void preview_pal_cb(unsigned int i, unsigned char rgb[3])
{
	if (i < 256u) {
		g_preview_pal[i] = ((uint32_t)rgb[0] << 16)
			| ((uint32_t)rgb[1] << 8)
			| (uint32_t)rgb[2];
	}
}

static struct key_event make_mouse_ev(int mouse_type, int button, int state, int x, int y, schism_keymod_t mod)
{
	struct key_event k;
	memset(&k, 0, sizeof(k));
	k.mouse = mouse_type;
	k.mouse_button = button;
	k.state = state;
	k.mod = mod;
	k.fx = (uint32_t)x;
	k.fy = (uint32_t)y;
	k.rx = 8;
	k.ry = 8;
	k.x = x / 8;
	k.y = y / 8;
	return k;
}

static struct key_event make_key_ev(schism_keysym_t sym, int state, schism_keymod_t mod, const char *text)
{
	struct key_event k;
	memset(&k, 0, sizeof(k));
	k.mouse = MOUSE_NONE;
	k.sym = sym;
	k.state = state;
	k.mod = mod;
	k.text = text;
	return k;
}

/* --------------------------------------------------------------------- */
/* Test 1: .it STFX round-trip & vanilla IT / corrupt trailer safety */

testresult_t test_steroid_it_stfx_roundtrip(void)
{
	char tmp_base[TEST_TEMP_FILE_NAME_LENGTH];
	char it_path[TEST_TEMP_FILE_NAME_LENGTH + 8];
	char demo_rt_base[TEST_TEMP_FILE_NAME_LENGTH];
	char demo_rt_path[TEST_TEMP_FILE_NAME_LENGTH + 8];

	REQUIRE(util_initumask() == 0);
	song_initialise();
	stretch_engine_init();
	song_init_modplug();

	REQUIRE(test_temp_file(tmp_base, NULL, 0));
	snprintf(it_path, sizeof(it_path), "%s.it", tmp_base);
	REQUIRE(test_temp_file(demo_rt_base, NULL, 0));
	snprintf(demo_rt_path, sizeof(demo_rt_path), "%s.it", demo_rt_base);

	/* 1. Default samples -> vanilla IT file with NO XFTS trailer */
	REQUIRE(make_mono16_sample(&current_song->samples[1], 1024, 44100, 220.0));
	REQUIRE(make_mono16_sample(&current_song->samples[2], 1024, 44100, 330.0));
	REQUIRE(make_mono16_sample(&current_song->samples[3], 1024, 44100, 440.0));

	ASSERT(song_save(it_path, "IT") == SAVE_SUCCESS);

	uint8_t *raw = NULL;
	size_t raw_len = 0;
	ASSERT(read_entire_file(it_path, &raw, &raw_len));
	ASSERT(raw_len > 16);
	ASSERT(memcmp(raw + raw_len - 4, "XFTS", 4) != 0);
	free(raw);
	raw = NULL;

	/* 2. Modify sample 1 & sample 3 steroid_fx and round-trip via song_save / song_load_unchecked */
	steroid_sample_fx_t fx1_orig;
	steroid_fx_init_defaults(&fx1_orig);
	fx1_orig.bypass_flags = STEROID_BYPASS_DB | STEROID_BYPASS_REV;
	fx1_orig.echo_taps = STEROID_TAP_A | STEROID_TAP_C | STEROID_TAP_D;
	fx1_orig.db_fms_mode = STEROID_DB_FAST;
	fx1_orig.pitch_semitones = -4;
	fx1_orig.pitch_cents = 25;
	fx1_orig.pitch_target_sec = 1.75f;
	fx1_orig.pitch_keep_formant = true;
	fx1_orig.pitch_wrap_loop = true;
	fx1_orig.eq_low_db = 4.5f;
	fx1_orig.eq_mid_db = -2.25f;
	fx1_orig.eq_hi_db = 6.0f;
	fx1_orig.db_comp = 62.5f;
	fx1_orig.db_make_db = 5.5f;
	fx1_orig.echo_mix = 33.0f;
	fx1_orig.echo_delay_ms = 345.0f;
	fx1_orig.echo_fbk = 55.0f;
	fx1_orig.echo_spread = 60.0f;
	fx1_orig.echo_drive = 20.0f;
	fx1_orig.echo_mod = 30.0f;
	fx1_orig.echo_diff = 40.0f;
	fx1_orig.echo_eq = 72.0f;
	fx1_orig.rev_mix = 44.0f;
	fx1_orig.rev_predelay_ms = 35.0f;
	fx1_orig.rev_decay_sec = 4.5f;
	fx1_orig.rev_damp = 45.0f;
	fx1_orig.rev_shape = 65.0f;
	fx1_orig.rev_diff = 80.0f;
	fx1_orig.rev_mod = 35.0f;
	fx1_orig.rev_eq = 28.0f;

	steroid_sample_fx_t fx3_orig;
	steroid_fx_init_defaults(&fx3_orig);
	fx3_orig.bypass_flags = STEROID_BYPASS_EQ | STEROID_BYPASS_PITCH | STEROID_BYPASS_ECHO;
	fx3_orig.echo_taps = STEROID_TAP_B | STEROID_TAP_D;
	fx3_orig.db_fms_mode = STEROID_DB_SLOW;
	fx3_orig.pitch_semitones = 7;
	fx3_orig.pitch_cents = -15;
	fx3_orig.pitch_target_sec = 0.0f;
	fx3_orig.pitch_keep_formant = false;
	fx3_orig.pitch_wrap_loop = false;
	fx3_orig.eq_low_db = -6.0f;
	fx3_orig.eq_mid_db = 3.0f;
	fx3_orig.eq_hi_db = -4.5f;
	fx3_orig.db_comp = 80.0f;
	fx3_orig.db_make_db = -2.5f;
	fx3_orig.echo_mix = 18.0f;
	fx3_orig.echo_delay_ms = 120.0f;
	fx3_orig.echo_fbk = 22.0f;
	fx3_orig.rev_mix = 25.0f;
	fx3_orig.rev_decay_sec = 1.6f;

	current_song->samples[1].steroid_fx = fx1_orig;
	current_song->samples[3].steroid_fx = fx3_orig;

	ASSERT(song_save(it_path, "IT") == SAVE_SUCCESS);
	ASSERT(read_entire_file(it_path, &raw, &raw_len));
	ASSERT(raw_len > 28);
	ASSERT(memcmp(raw + raw_len - 4, "XFTS", 4) == 0);
	free(raw);
	raw = NULL;

	/* Clear song and verify defaults restored */
	song_new(0);
	ASSERT(steroid_fx_is_default(&current_song->samples[1].steroid_fx));
	ASSERT(steroid_fx_is_default(&current_song->samples[2].steroid_fx));
	ASSERT(steroid_fx_is_default(&current_song->samples[3].steroid_fx));

	/* Reload and verify every parameter & bypass bit */
	ASSERT(song_load_unchecked(it_path) == 1);
	ASSERT(fx_equal(&current_song->samples[1].steroid_fx, &fx1_orig));
	ASSERT(steroid_fx_is_default(&current_song->samples[2].steroid_fx));
	ASSERT(fx_equal(&current_song->samples[3].steroid_fx, &fx3_orig));

	/* 3. Corrupt trailing bytes must load safely without crashing or garbage FX */
	FILE *cf = fopen(it_path, "ab");
	REQUIRE(cf != NULL);
	static const uint8_t garbage[24] = "CORRUPT_TAIL_DATA_123456";
	fwrite(garbage, 1, sizeof(garbage), cf);
	fclose(cf);

	ASSERT(song_load_unchecked(it_path) == 1);
	ASSERT(steroid_fx_is_default(&current_song->samples[1].steroid_fx));
	ASSERT(steroid_fx_is_default(&current_song->samples[3].steroid_fx));

	/* Also verify crafted bogus XFTS footer doesn't crash or load garbage */
	cf = fopen(it_path, "ab");
	REQUIRE(cf != NULL);
	uint8_t bogus_ftr[8] = { 0xFF, 0xFF, 0xFF, 0x7F, 'X', 'F', 'T', 'S' };
	fwrite(bogus_ftr, 1, sizeof(bogus_ftr), cf);
	fclose(cf);

	ASSERT(song_load_unchecked(it_path) == 1);
	ASSERT(steroid_fx_is_default(&current_song->samples[1].steroid_fx));

	/* 4. Round-trip demos/steroid_demo.it through fmt_it_load_song / fmt_it_save_song */
	const char *demo_path = find_demo_it_path();
	if (demo_path) {
		slurp_t demo_slurp;
		song_t *s_demo = csf_allocate();
		song_t *s_rt = csf_allocate();
		REQUIRE(s_demo != NULL && s_rt != NULL);
		REQUIRE(slurp(&demo_slurp, demo_path, NULL, 0) == 0);
		ASSERT(fmt_it_load_song(s_demo, &demo_slurp, 0) == LOAD_SUCCESS);
		unslurp(&demo_slurp);

		/* Verify expected demo values loaded */
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.db_comp, 45.0f));
		ASSERT(s_demo->samples[1].steroid_fx.db_fms_mode == STEROID_DB_MED);
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.db_make_db, 3.0f));
		ASSERT(s_demo->samples[1].steroid_fx.pitch_semitones == -3);
		ASSERT(s_demo->samples[1].steroid_fx.pitch_keep_formant == true);
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.echo_mix, 28.0f));
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.echo_delay_ms, 280.0f));
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.echo_fbk, 42.0f));
		ASSERT(s_demo->samples[1].steroid_fx.echo_taps == (STEROID_TAP_A | STEROID_TAP_B));
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.rev_mix, 32.0f));
		ASSERT(fx_float_near(s_demo->samples[1].steroid_fx.rev_decay_sec, 3.2f));
		ASSERT(steroid_fx_is_default(&s_demo->samples[4].steroid_fx));

		disko_t ds;
		REQUIRE(disko_open(&ds, demo_rt_path) == 0);
		ASSERT(fmt_it_save_song(&ds, s_demo) == SAVE_SUCCESS);
		ASSERT(disko_close(&ds, 0) == DW_OK);

		slurp_t rt_slurp;
		REQUIRE(slurp(&rt_slurp, demo_rt_path, NULL, 0) == 0);
		ASSERT(fmt_it_load_song(s_rt, &rt_slurp, 0) == LOAD_SUCCESS);
		unslurp(&rt_slurp);

		for (int i = 1; i <= 4; i++)
			ASSERT(fx_equal(&s_demo->samples[i].steroid_fx, &s_rt->samples[i].steroid_fx));

		csf_free(s_demo);
		csf_free(s_rt);
	}

	remove(it_path);
	remove(demo_rt_path);
	if (current_song) {
		csf_free(current_song);
		current_song = NULL;
	}
	stretch_engine_quit();
	util_quitumask();

	RETURN_PASS;
}

/* --------------------------------------------------------------------- */
/* Test 2: DSP Chain (EQ -> DB -> Echo -> Reverb + Rubber Band Pitch) */

testresult_t test_steroid_dsp_chain(void)
{
	const uint32_t sr = 44100u;
	struct steroid_dsp_pool *pool = steroid_dsp_pool_create();
	REQUIRE(pool != NULL);

	/* --- A. 3-Band EQ --- */
	{
		const uint32_t N = 4096u;
		float *in_l = (float *)malloc(N * sizeof(float));
		float *in_r = (float *)malloc(N * sizeof(float));
		float *out_l = (float *)malloc(N * sizeof(float));
		float *out_r = (float *)malloc(N * sizeof(float));
		REQUIRE(in_l && in_r && out_l && out_r);

		for (uint32_t i = 0; i < N; i++) {
			float v = 0.25f * sinf(2.0f * (float)M_PI * 80.0f * (float)i / (float)sr);
			in_l[i] = v;
			in_r[i] = v;
		}

		/* Auto-bypass bit-exactness */
		steroid_sample_fx_t fx;
		steroid_fx_init_defaults(&fx);
		memcpy(out_l, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 1, &fx, out_l, out_r, N, sr);
		ASSERT(memcmp(out_l, in_l, N * sizeof(float)) == 0);
		ASSERT(memcmp(out_r, in_r, N * sizeof(float)) == 0);

		/* Manual bypass bit-exactness */
		fx.eq_low_db = 9.0f;
		fx.eq_hi_db = -12.0f;
		fx.bypass_flags = STEROID_BYPASS_EQ;
		steroid_dsp_process_block_direct(pool, 1, &fx, out_l, out_r, N, sr);
		ASSERT(memcmp(out_l, in_l, N * sizeof(float)) == 0);

		/* Low boost (+9dB): 80Hz boosted strongly vs 5kHz near unity */
		steroid_dsp_pool_reset_sample(pool, 1);
		fx.bypass_flags = 0;
		fx.eq_low_db = 9.0f;
		fx.eq_mid_db = 0.0f;
		fx.eq_hi_db = 0.0f;

		memcpy(out_l, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 1, &fx, out_l, out_r, N, sr);
		double rms_80_in = calc_rms(in_l, 1024, N);
		double rms_80_out = calc_rms(out_l, 1024, N);
		ASSERT(rms_80_out > rms_80_in * 2.1);

		for (uint32_t i = 0; i < N; i++) {
			float v = 0.25f * sinf(2.0f * (float)M_PI * 5000.0f * (float)i / (float)sr);
			in_l[i] = in_r[i] = v;
		}
		steroid_dsp_pool_reset_sample(pool, 1);
		memcpy(out_l, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 1, &fx, out_l, out_r, N, sr);
		double rms_5k_in = calc_rms(in_l, 1024, N);
		double rms_5k_out = calc_rms(out_l, 1024, N);
		ASSERT(fabs(rms_5k_out / rms_5k_in - 1.0) < 0.08);

		/* High cut (-12dB): 10kHz attenuated strongly */
		for (uint32_t i = 0; i < N; i++) {
			float v = 0.25f * sinf(2.0f * (float)M_PI * 10000.0f * (float)i / (float)sr);
			in_l[i] = in_r[i] = v;
		}
		steroid_dsp_pool_reset_sample(pool, 1);
		fx.eq_low_db = 0.0f;
		fx.eq_hi_db = -12.0f;
		memcpy(out_l, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 1, &fx, out_l, out_r, N, sr);
		double rms_10k_in = calc_rms(in_l, 1024, N);
		double rms_10k_out = calc_rms(out_l, 1024, N);
		ASSERT(rms_10k_out < rms_10k_in * 0.40);

		free(in_l);
		free(in_r);
		free(out_l);
		free(out_r);
	}

	/* --- B. MJUC Variable-Mu DB Compressor --- */
	{
		const uint32_t N = 4096u;
		float *in_l = (float *)malloc(N * sizeof(float));
		float *in_r = (float *)malloc(N * sizeof(float));
		float *out_fast = (float *)malloc(N * sizeof(float));
		float *out_slow = (float *)malloc(N * sizeof(float));
		float *out_r = (float *)malloc(N * sizeof(float));
		REQUIRE(in_l && in_r && out_fast && out_slow && out_r);

		for (uint32_t i = 0; i < N; i++) {
			float v = 0.98f * sinf(2.0f * (float)M_PI * 1000.0f * (float)i / (float)sr);
			in_l[i] = v;
			in_r[i] = v;
		}

		/* Auto-bypass & manual bypass bit-exactness */
		steroid_sample_fx_t fx;
		steroid_fx_init_defaults(&fx);
		steroid_dsp_pool_reset_sample(pool, 2);
		memcpy(out_fast, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 2, &fx, out_fast, out_r, N, sr);
		ASSERT(memcmp(out_fast, in_l, N * sizeof(float)) == 0);

		fx.db_comp = 70.0f;
		fx.db_make_db = 6.0f;
		fx.bypass_flags = STEROID_BYPASS_DB;
		steroid_dsp_process_block_direct(pool, 2, &fx, out_fast, out_r, N, sr);
		ASSERT(memcmp(out_fast, in_l, N * sizeof(float)) == 0);

		/* Gain reduction at comp=70%, FAST vs SLOW attack envelope */
		fx.bypass_flags = 0;
		fx.db_comp = 70.0f;
		fx.db_make_db = 0.0f;
		fx.db_fms_mode = STEROID_DB_FAST;
		steroid_dsp_pool_reset_sample(pool, 2);
		memcpy(out_fast, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 2, &fx, out_fast, out_r, N, sr);

		fx.db_fms_mode = STEROID_DB_SLOW;
		steroid_dsp_pool_reset_sample(pool, 2);
		memcpy(out_slow, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 2, &fx, out_slow, out_r, N, sr);

		double in_rms = calc_rms(in_l, 0, N);
		double fast_steady_rms = calc_rms(out_fast, 2048, N);
		ASSERT(fast_steady_rms < in_rms * 0.65);

		/* During initial 10ms attack (441 frames), FAST clamps down faster than SLOW */
		double fast_atk_rms = calc_rms(out_fast, 0, 441);
		double slow_atk_rms = calc_rms(out_slow, 0, 441);
		ASSERT(fast_atk_rms < slow_atk_rms * 0.90);

		/* Makeup +6 dB (~2x amplitude) */
		for (uint32_t i = 0; i < N; i++) {
			in_l[i] = 0.20f * sinf(2.0f * (float)M_PI * 1000.0f * (float)i / (float)sr);
			in_r[i] = in_l[i];
		}
		fx.db_comp = 0.0f;
		fx.db_make_db = 6.0f;
		steroid_dsp_pool_reset_sample(pool, 2);
		memcpy(out_fast, in_l, N * sizeof(float));
		memcpy(out_r, in_r, N * sizeof(float));
		steroid_dsp_process_block_direct(pool, 2, &fx, out_fast, out_r, N, sr);
		double ratio = calc_rms(out_fast, 512, N) / calc_rms(in_l, 512, N);
		ASSERT(ratio > 1.95 && ratio < 2.04);

		free(in_l);
		free(in_r);
		free(out_fast);
		free(out_slow);
		free(out_r);
	}

	/* --- C. ECHO (Tap offsets A vs A+B, decay, auto-sleep) --- */
	{
		const uint32_t N = 4096u;
		float *l = (float *)calloc(N, sizeof(float));
		float *r = (float *)calloc(N, sizeof(float));
		REQUIRE(l && r);

		steroid_sample_fx_t fx;
		steroid_fx_init_defaults(&fx);
		fx.echo_mix = 50.0f;
		fx.echo_delay_ms = 50.0f; /* 2205 samples @ 44100 Hz; Tap B = 37.5ms = 1653.75 samples */
		fx.echo_fbk = 40.0f;
		fx.echo_spread = 0.0f;
		fx.echo_mod = 0.0f;
		fx.echo_taps = STEROID_TAP_A;

		/* Tap A only */
		steroid_dsp_pool_reset_sample(pool, 3);
		l[0] = 1.0f;
		r[0] = 1.0f;
		steroid_dsp_process_block_direct(pool, 3, &fx, l, r, N, sr);
		ASSERT(fabsf(l[1654]) < 1e-4f); /* No tap B */
		ASSERT(l[2205] > 0.45f);         /* Exact 50ms tap A */

		/* Tap A+B */
		memset(l, 0, N * sizeof(float));
		memset(r, 0, N * sizeof(float));
		l[0] = 1.0f;
		r[0] = 1.0f;
		fx.echo_taps = STEROID_TAP_A | STEROID_TAP_B;
		steroid_dsp_pool_reset_sample(pool, 3);
		steroid_dsp_process_block_direct(pool, 3, &fx, l, r, N, sr);
		ASSERT(l[1653] > 0.08f || l[1654] > 0.08f); /* 37.5ms Tap B */
		ASSERT(l[2205] > 0.30f);                   /* 50.0ms Tap A */

		/* Tail decay + auto-sleep via real mixer bus pool */
		song_t *csf = csf_allocate();
		REQUIRE(csf != NULL);
		csf->mix_frequency = sr;
		csf->samples[1].steroid_fx = fx;

		const uint32_t BLK = MIXBUFFERSIZE;
		int32_t *csf_bus = steroid_dsp_acquire_bus(csf->steroid_dsp, 1, BLK, 0);
		REQUIRE(csf_bus != NULL);
		csf_bus[0] = 67108864; /* 0.5 full scale impulse L */
		csf_bus[1] = 67108864; /* 0.5 full scale impulse R */

		memset(csf->mix_buffer, 0, BLK * 2 * sizeof(int32_t));
		steroid_dsp_process_and_mix(csf, BLK);
		ASSERT(steroid_dsp_has_active_tails(csf->steroid_dsp));

		bool slept = false;
		double prev_block_rms = 1e9;
		int monotonic_check_blocks = 0;
		for (int b = 0; b < 400; b++) {
			memset(csf->mix_buffer, 0, BLK * 2 * sizeof(int32_t));
			steroid_dsp_process_and_mix(csf, BLK);
			if (b >= 6 && b <= 32) {
				double acc = 0.0;
				for (uint32_t i = 0; i < BLK * 2; i++) {
					double v = (double)csf->mix_buffer[i] / 134217728.0;
					acc += v * v;
				}
				double brms = sqrt(acc / (double)(BLK * 2));
				if (brms > 1e-6 && b > 10 && (b % 6 == 0)) {
					ASSERT(brms < prev_block_rms);
					prev_block_rms = brms;
					monotonic_check_blocks++;
				}
			}
			if (!steroid_dsp_has_active_tails(csf->steroid_dsp)) {
				slept = true;
				break;
			}
		}
		ASSERT(monotonic_check_blocks >= 1);
		ASSERT(slept);

		csf_free(csf);
		free(l);
		free(r);
	}

	/* --- D. REV (Predelay silence & stereo diffuse tail) --- */
	{
		const uint32_t N = 22050u; /* 0.5s */
		float *l = (float *)calloc(N, sizeof(float));
		float *r = (float *)calloc(N, sizeof(float));
		REQUIRE(l && r);

		steroid_sample_fx_t fx;
		steroid_fx_init_defaults(&fx);
		fx.rev_mix = 50.0f;
		fx.rev_predelay_ms = 25.0f; /* 1102.5 samples @ 44100 Hz */
		fx.rev_decay_sec = 2.0f;

		steroid_dsp_pool_reset_sample(pool, 4);
		l[0] = 1.0f;
		r[0] = 1.0f;
		steroid_dsp_process_block_direct(pool, 4, &fx, l, r, N, sr);

		/* Silence strictly before 25ms predelay (i = 1..1100) */
		for (uint32_t i = 1; i < 1100u; i++) {
			ASSERT(fabsf(l[i]) < 1e-6f);
			ASSERT(fabsf(r[i]) < 1e-6f);
		}

		/* Rich stereo diffuse tail after predelay */
		double rms_l = calc_rms(l, 2205u, N);
		double rms_r = calc_rms(r, 2205u, N);
		double diff_acc = 0.0;
		for (uint32_t i = 2205u; i < N; i++) {
			double d = (double)l[i] - (double)r[i];
			diff_acc += d * d;
		}
		double diff_rms = sqrt(diff_acc / (double)(N - 2205u));
		ASSERT_PRINTF(rms_l > 0.0005 && rms_r > 0.0005 && diff_rms > 0.0002,
			"rev tail too quiet/mono: rms_l=%.6f rms_r=%.6f diff=%.6f",
			rms_l, rms_r, diff_rms);

		free(l);
		free(r);
	}

	/* --- E. Pitch Shift (Rubber Band R3) + full chain NaN/Inf audit --- */
	{
		stretch_engine_init();
		song_t *csf = csf_allocate();
		REQUIRE(csf != NULL);
		REQUIRE(make_mono16_sample(&csf->samples[1], sr, sr, 330.0));

		size_t orig_bytes = (size_t)csf->samples[1].length * sizeof(int16_t);
		int16_t *orig_copy = (int16_t *)malloc(orig_bytes);
		REQUIRE(orig_copy != NULL);
		memcpy(orig_copy, csf->samples[1].data, orig_bytes);

		steroid_sample_fx_t *fx = &csf->samples[1].steroid_fx;
		fx->pitch_semitones = -3;
		fx->pitch_keep_formant = true;
		fx->pitch_wrap_loop = true;
		fx->eq_low_db = 4.0f;
		fx->eq_hi_db = -3.0f;
		fx->db_comp = 55.0f;
		fx->db_make_db = 3.0f;
		fx->echo_mix = 30.0f;
		fx->echo_delay_ms = 240.0f;
		fx->echo_taps = STEROID_TAP_A | STEROID_TAP_B;
		fx->rev_mix = 35.0f;
		fx->rev_decay_sec = 2.8f;

		stretch_buffer_t *buf = steroid_pitch_render_sync(csf, 1);
		REQUIRE(buf != NULL);
		ASSERT(buf->pcm_data != NULL);
		ASSERT(buf->length == sr);
		ASSERT(buf->channels == 1u);

		/* Original sample->data must remain 100% untouched */
		ASSERT(memcmp(csf->samples[1].data, orig_copy, orig_bytes) == 0);

		/* Guard frames continuity for wrap_loop=true */
		for (uint32_t g = 0; g < STRETCH_GUARD_FRAMES; g++) {
			ASSERT(buf->pcm_alloc[g] == buf->pcm_data[buf->length - STRETCH_GUARD_FRAMES + g]);
			ASSERT(buf->pcm_data[buf->length + g] == buf->pcm_data[g]);
		}

		/* Feed shifted PCM through full EQ -> DB -> Echo -> Reverb chain */
		float *fl = (float *)malloc(buf->length * sizeof(float));
		float *fr = (float *)malloc(buf->length * sizeof(float));
		REQUIRE(fl && fr);

		double shifted_acc = 0.0;
		for (uint32_t i = 0; i < buf->length; i++) {
			float v = (float)buf->pcm_data[i] / 32768.0f;
			fl[i] = v;
			fr[i] = v;
			shifted_acc += (double)v * (double)v;
		}
		ASSERT(sqrt(shifted_acc / (double)buf->length) > 0.05);

		steroid_dsp_pool_reset_sample(pool, 5);
		steroid_dsp_process_block_direct(pool, 5, fx, fl, fr, buf->length, sr);

		double chain_acc = 0.0;
		for (uint32_t i = 0; i < buf->length; i++) {
			ASSERT(isfinite(fl[i]) && isfinite(fr[i]));
			ASSERT(fabsf(fl[i]) < 16.0f && fabsf(fr[i]) < 16.0f);
			chain_acc += (double)fl[i] * (double)fl[i];
		}
		ASSERT(sqrt(chain_acc / (double)buf->length) > 0.02);

		free(fl);
		free(fr);
		free(orig_copy);
		stretch_buf_unref(buf);
		csf_free(csf);
		stretch_engine_quit();
	}

	steroid_dsp_pool_destroy(pool);
	RETURN_PASS;
}

/* --------------------------------------------------------------------- */
/* Test 3: UI hit-testing, mouse/keyboard interaction, non-interference */

testresult_t test_steroid_ui_and_input(void)
{
	song_initialise();
	stretch_engine_init();
	song_init_modplug();

	REQUIRE(make_mono16_sample(&current_song->samples[1], 44100, 44100, 220.0));
	REQUIRE(make_mono16_sample(&current_song->samples[2], 22050, 44100, 440.0));

	sample_list_load_page(pages + PAGE_SAMPLE_LIST);
	set_page(PAGE_SAMPLE_LIST);
	sample_set(1);

	steroid_ui_state_t *st = steroid_ui_get_state();
	steroid_ui_draw_rack(1);

	/* 1. All hit rects populated cleanly */
	for (int id = 1; id < STEROID_CTRL_COUNT; id++) {
		ASSERT_PRINTF(st->rects[id].w > 0 && st->rects[id].h > 0,
			"rect %d invalid (%dx%d)", id, st->rects[id].w, st->rects[id].h);
	}

	song_sample_t *s1 = &current_song->samples[1];
	struct key_event ev;

	/* 2. Knob vertical drag updates value + tooltip, Shift 4x slower, dblclick resets */
	{
		const steroid_rect_t *r = &st->rects[STEROID_CTRL_EQ_LOW];
		int cx = r->x + r->w / 2;
		int cy = r->y + r->h / 2;

		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, cx, cy, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(st->active_ctrl == STEROID_CTRL_EQ_LOW);
		ASSERT(st->tooltip_visible);

		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_DRAG, cx, cy - 22, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		float normal_val = s1->steroid_fx.eq_low_db;
		ASSERT(normal_val > 4.5f && normal_val < 5.1f);
		char readout[64];
		steroid_ui_format_readout(STEROID_CTRL_EQ_LOW, s1, readout, sizeof(readout));
		ASSERT(strstr(readout, "EQ LOW:") != NULL);

		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, cx, cy - 22, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(st->active_ctrl == STEROID_CTRL_NONE);

		/* Double-click reset */
		ev = make_mouse_ev(MOUSE_DBLCLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, cx, cy, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(fx_float_near(s1->steroid_fx.eq_low_db, 0.0f));

		/* Shift fine mode moves 4x slower */
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, cx, cy, SCHISM_KEYMOD_SHIFT);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_DRAG, cx, cy - 22, SCHISM_KEYMOD_SHIFT);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		float fine_val = s1->steroid_fx.eq_low_db;
		ASSERT(fabsf(fine_val * 4.0f - normal_val) < 0.05f);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, cx, cy - 22, SCHISM_KEYMOD_SHIFT);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
	}

	/* 3. Clicking EQ, DB, Pitch Shift, ECHO, REV labels toggles manual bypass flags */
	{
		static const struct {
			int ctrl;
			uint16_t mask;
		} byps[] = {
			{ STEROID_CTRL_BYPASS_EQ,    STEROID_BYPASS_EQ },
			{ STEROID_CTRL_BYPASS_DB,    STEROID_BYPASS_DB },
			{ STEROID_CTRL_BYPASS_PITCH, STEROID_BYPASS_PITCH },
			{ STEROID_CTRL_BYPASS_ECHO,  STEROID_BYPASS_ECHO },
			{ STEROID_CTRL_BYPASS_REV,   STEROID_BYPASS_REV },
		};
		for (size_t i = 0; i < ARRAY_SIZE(byps); i++) {
			const steroid_rect_t *r = &st->rects[byps[i].ctrl];
			int cx = r->x + r->w / 2;
			int cy = r->y + r->h / 2;
			ASSERT((s1->steroid_fx.bypass_flags & byps[i].mask) == 0);
			ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, cx, cy, 0);
			ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
			ASSERT((s1->steroid_fx.bypass_flags & byps[i].mask) == byps[i].mask);
			ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, cx, cy, 0);
			steroid_ui_handle_key(&ev, 1);

			ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, cx, cy, 0);
			ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
			ASSERT((s1->steroid_fx.bypass_flags & byps[i].mask) == 0);
			ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, cx, cy, 0);
			steroid_ui_handle_key(&ev, 1);
		}
	}

	/* 4. Clicking A/B/C/D toggles echo_taps */
	{
		static const struct {
			int ctrl;
			uint8_t mask;
		} taps[] = {
			{ STEROID_CTRL_TAP_A, STEROID_TAP_A },
			{ STEROID_CTRL_TAP_B, STEROID_TAP_B },
			{ STEROID_CTRL_TAP_C, STEROID_TAP_C },
			{ STEROID_CTRL_TAP_D, STEROID_TAP_D },
		};
		uint8_t cur = s1->steroid_fx.echo_taps;
		for (size_t i = 0; i < ARRAY_SIZE(taps); i++) {
			const steroid_rect_t *r = &st->rects[taps[i].ctrl];
			ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r->x + r->w / 2, r->y + r->h / 2, 0);
			ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
			cur ^= taps[i].mask;
			ASSERT(s1->steroid_fx.echo_taps == cur);
			ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r->x + r->w / 2, r->y + r->h / 2, 0);
			steroid_ui_handle_key(&ev, 1);
		}
	}

	/* 5. Pitch Shift spinners, inline typing (-6 + Return), KEEP FORMANT & WRAP */
	{
		const steroid_rect_t *r_up = &st->rects[STEROID_CTRL_PITCH_SEMI_UP];
		const steroid_rect_t *r_dn = &st->rects[STEROID_CTRL_PITCH_SEMI_DN];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_up->x + 2, r_up->y + 2, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->steroid_fx.pitch_semitones == 1);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_up->x + 2, r_up->y + 2, 0);
		steroid_ui_handle_key(&ev, 1);

		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_dn->x + 2, r_dn->y + 2, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->steroid_fx.pitch_semitones == 0);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_dn->x + 2, r_dn->y + 2, 0);
		steroid_ui_handle_key(&ev, 1);

		/* Inline typing "-6" + Return */
		const steroid_rect_t *r_box = &st->rects[STEROID_CTRL_PITCH_SEMI_BOX];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_box->x + 5, r_box->y + 5, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(st->edit_field == STEROID_EDIT_SEMI);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_box->x + 5, r_box->y + 5, 0);
		steroid_ui_handle_key(&ev, 1);

		/* Verify classic keys still return 0 during inline edit! */
		ev = make_key_ev(SCHISM_KEYSYM_F5, KEY_PRESS, 0, NULL);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 0);
		ev = make_key_ev(SCHISM_KEYSYM_z, KEY_PRESS, 0, "z");
		ASSERT(steroid_ui_handle_key(&ev, 1) == 0);

		ev = make_key_ev(SCHISM_KEYSYM_MINUS, KEY_PRESS, 0, "-");
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ev = make_key_ev(SCHISM_KEYSYM_6, KEY_PRESS, 0, "6");
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ev = make_key_ev(SCHISM_KEYSYM_RETURN, KEY_PRESS, 0, NULL);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(st->edit_field == STEROID_EDIT_NONE);
		ASSERT(s1->steroid_fx.pitch_semitones == -6);

		/* KEEP FORMANT & WRAP */
		const steroid_rect_t *r_kf = &st->rects[STEROID_CTRL_PITCH_FORMANT];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_kf->x + 3, r_kf->y + 3, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->steroid_fx.pitch_keep_formant == true);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_kf->x + 3, r_kf->y + 3, 0);
		steroid_ui_handle_key(&ev, 1);

		const steroid_rect_t *r_wr = &st->rects[STEROID_CTRL_PITCH_WRAP];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_wr->x + 3, r_wr->y + 3, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->steroid_fx.pitch_wrap_loop == true);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_wr->x + 3, r_wr->y + 3, 0);
		steroid_ui_handle_key(&ev, 1);
	}

	/* 6. Old Functions sliders (DV, GV, DP), DP toggle, VW buttons */
	{
		const steroid_rect_t *r_dv = &st->rects[STEROID_CTRL_OLD_DV];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_dv->x + 5, r_dv->y + 5, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->volume == 0);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_dv->x + 5, r_dv->y + 5, 0);
		steroid_ui_handle_key(&ev, 1);

		const steroid_rect_t *r_gv = &st->rects[STEROID_CTRL_OLD_GV];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_gv->x + r_gv->w / 2, r_gv->y + 5, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->global_volume >= 24 && s1->global_volume <= 40);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_gv->x + r_gv->w / 2, r_gv->y + 5, 0);
		steroid_ui_handle_key(&ev, 1);

		const steroid_rect_t *r_dp = &st->rects[STEROID_CTRL_OLD_DP];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_dp->x + r_dp->w - 5, r_dp->y + 5, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT((s1->flags & CHN_PANNING) != 0);
		ASSERT(s1->panning >= 240);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_dp->x + r_dp->w - 5, r_dp->y + 5, 0);
		steroid_ui_handle_key(&ev, 1);

		const steroid_rect_t *r_dpl = &st->rects[STEROID_CTRL_OLD_DP_LABEL];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_dpl->x + 4, r_dpl->y + 4, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT((s1->flags & CHN_PANNING) == 0);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_dpl->x + 4, r_dpl->y + 4, 0);
		steroid_ui_handle_key(&ev, 1);

		const steroid_rect_t *r_vw = &st->rects[STEROID_CTRL_OLD_VW_SQUARE];
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_PRESS, r_vw->x + 5, r_vw->y + 5, 0);
		ASSERT(steroid_ui_handle_key(&ev, 1) == 1);
		ASSERT(s1->vib_type == VIB_SQUARE);
		ev = make_mouse_ev(MOUSE_CLICK, MOUSE_BUTTON_LEFT, KEY_RELEASE, r_vw->x + 5, r_vw->y + 5, 0);
		steroid_ui_handle_key(&ev, 1);
	}

	/* 7. Classic F3 keys NEVER intercepted */
	{
		static const schism_keysym_t classic_keys[] = {
			SCHISM_KEYSYM_F1, SCHISM_KEYSYM_F2, SCHISM_KEYSYM_F3, SCHISM_KEYSYM_F4,
			SCHISM_KEYSYM_F5, SCHISM_KEYSYM_F6, SCHISM_KEYSYM_F7, SCHISM_KEYSYM_F8,
			SCHISM_KEYSYM_PAGEUP, SCHISM_KEYSYM_PAGEDOWN,
			SCHISM_KEYSYM_z, SCHISM_KEYSYM_q, SCHISM_KEYSYM_SPACE,
		};
		for (size_t i = 0; i < ARRAY_SIZE(classic_keys); i++) {
			ev = make_key_ev(classic_keys[i], KEY_PRESS, 0, NULL);
			ASSERT(steroid_ui_handle_key(&ev, 1) == 0);
		}
	}

	/* 8. Switching samples updates rack cleanly */
	sample_set(2);
	ASSERT(sample_get_current() == 2);
	steroid_ui_draw_rack(2);
	ASSERT(st->sample_id == 2);
	ASSERT(st->active_ctrl == STEROID_CTRL_NONE);
	ASSERT(st->edit_field == STEROID_EDIT_NONE);
	char r2[64];
	steroid_ui_format_readout(STEROID_CTRL_PITCH_SEMI_BOX, &current_song->samples[2], r2, sizeof(r2));
	ASSERT(strcmp(r2, "PITCH SEMI: +0") == 0);

	stretch_engine_wait_idle();
	steroid_ui_reset();
	if (current_song) {
		csf_free(current_song);
		current_song = NULL;
	}
	stretch_engine_quit();
	RETURN_PASS;
}

/* --------------------------------------------------------------------- */
/* Test 4: Full 640x400 F3 VGA render + 1280x800 PNG preview */

testresult_t test_steroid_f3_preview(void)
{
	const char *demo_path = find_demo_it_path();
	REQUIRE(demo_path != NULL);

	char *saved_dotschism = cfg_dir_dotschism;
	char *saved_font = cfg_font;
	void *saved_audio_buf = audio_buffer;
	uint32_t saved_audio_samples = audio_buffer_samples;
	uint32_t saved_audio_chans = audio_output_channels;
	uint32_t saved_audio_bits = audio_output_bits;
	enum tracker_vis_style saved_vis = status.vis_style;

	char tmp_cfg_base[TEST_TEMP_FILE_NAME_LENGTH];
	REQUIRE(test_temp_file(tmp_cfg_base, NULL, 0));
	remove(tmp_cfg_base);
	dmoz_path_mkdir_recursive(tmp_cfg_base, 0777);

	cfg_dir_dotschism = tmp_cfg_base;
	cfg_font = (char *)"font.cfg";

	REQUIRE(util_initumask() == 0);
	song_initialise();
	stretch_engine_init();
	song_init_modplug();
	sample_list_load_page(pages + PAGE_SAMPLE_LIST);

	font_init();
	palette_load_preset(0);
	{
		unsigned char cx[16][3];
		for (int n = 0; n < 16; n++) {
			cx[n][0] = (unsigned char)(current_palette[n][0] << 2);
			cx[n][1] = (unsigned char)(current_palette[n][1] << 2);
			cx[n][2] = (unsigned char)(current_palette[n][2] << 2);
		}
		video_colors_iterate(cx, preview_pal_cb);
	}

	/* Provide silent stereo buffer for top-right oscilloscope like live app */
	audio_output_channels = 2;
	audio_output_bits = 16;
	audio_buffer_samples = 1024;
	audio_buffer = calloc(1024u * 2u, sizeof(int16_t));
	REQUIRE(audio_buffer != NULL);
	status.vis_style = VIS_OSCILLOSCOPE;

	ASSERT(song_load_unchecked(demo_path) == 1);
	stretch_engine_wait_idle();

	set_page(PAGE_SAMPLE_LIST);
	sample_set(1);
	redraw_screen();
	vgamem_flip();

	uint32_t *fb32 = (uint32_t *)calloc(640u * 400u, sizeof(uint32_t));
	uint8_t *rgb2x = (uint8_t *)calloc(1280u * 800u * 3u, 1);
	REQUIRE(fb32 != NULL && rgb2x != NULL);

	static const uint32_t zero_ml[80] = { 0 };
	for (uint32_t y = 0; y < 400u; y++)
		vgamem_scan32(y, fb32 + y * 640u, g_preview_pal, zero_ml, zero_ml);

	/* Assert non-black pixels across every region (640x400 native space) */
	struct {
		const char *name;
		int x0, y0, x1, y1;
	} regions[] = {
		{ "Sample List",  40, 104, 248, 360 },
		{ "Waveform",    488, 104, 620, 190 },
		{ "EQ & DB",     288, 200, 407, 263 },
		{ "Pitch Shift", 288, 266, 407, 333 },
		{ "Old Funcs",   411, 200, 631, 314 },
		{ "Echo & Rev",  288, 336, 631, 391 },
	};
	for (size_t i = 0; i < ARRAY_SIZE(regions); i++) {
		int non_black = 0;
		for (int y = regions[i].y0; y <= regions[i].y1; y++) {
			for (int x = regions[i].x0; x <= regions[i].x1; x++) {
				if ((fb32[y * 640 + x] & 0x00FFFFFFu) != 0u)
					non_black++;
			}
		}
		ASSERT_PRINTF(non_black > 50, "region %s had too few non-black pixels (%d)",
			regions[i].name, non_black);
	}

	/* 2x nearest-neighbor upscale to 1280x800 RGB24 */
	for (uint32_t y = 0; y < 400u; y++) {
		uint8_t *row0 = rgb2x + (size_t)(y * 2u) * 1280u * 3u;
		uint8_t *row1 = row0 + 1280u * 3u;
		for (uint32_t x = 0; x < 640u; x++) {
			uint32_t p = fb32[y * 640u + x];
			uint8_t r = (uint8_t)((p >> 16) & 0xFF);
			uint8_t g = (uint8_t)((p >> 8) & 0xFF);
			uint8_t b = (uint8_t)(p & 0xFF);
			size_t ox = (size_t)(x * 2u) * 3u;
			row0[ox + 0] = r; row0[ox + 1] = g; row0[ox + 2] = b;
			row0[ox + 3] = r; row0[ox + 4] = g; row0[ox + 5] = b;
			row1[ox + 0] = r; row1[ox + 1] = g; row1[ox + 2] = b;
			row1[ox + 3] = r; row1[ox + 4] = g; row1[ox + 5] = b;
		}
	}

	/* Save PNG only if parent directory exists (portable across machines/Wine) */
	if (dmoz_path_is_directory("/home/antigravity/.gemini/jetski/brain/v1/default/jetski_remote_agents_3p_devbox/1ece74b4-9215-4419-ad1b-ea21d9f3053f")) {
		ASSERT(write_rgb24_png(STEROID_PREVIEW_PNG_PATH, 1280, 800, rgb2x) == 1);
	}

	free(rgb2x);
	free(fb32);
	free(audio_buffer);
	audio_buffer = saved_audio_buf;
	audio_buffer_samples = saved_audio_samples;
	audio_output_channels = saved_audio_chans;
	audio_output_bits = saved_audio_bits;
	status.vis_style = saved_vis;

	{
		char *cfg_file = dmoz_path_concat(tmp_cfg_base, "config");
		if (cfg_file) {
			remove(cfg_file);
			free(cfg_file);
		}
		test_rmdir(tmp_cfg_base);
	}
	cfg_dir_dotschism = saved_dotschism;
	cfg_font = saved_font;

	steroid_ui_reset();
	if (current_song) {
		csf_free(current_song);
		current_song = NULL;
	}
	stretch_engine_quit();
	util_quitumask();

	RETURN_PASS;
}
