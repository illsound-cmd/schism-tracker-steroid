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
#include "steroid.h"
#include "steroid_dsp.h"
#include "steroid_ui.h"
#include "player/sndfile.h"
#include "song.h"
#include "keyboard.h"
#include "it.h"
#include "page.h"
#include "widget.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool g_edit_replace_all = false;

static inline bool rect_contains(const steroid_rect_t *r, int x, int y)
{
	return (r && r->w > 0 && r->h > 0
		&& x >= r->x && x < r->x + r->w
		&& y >= r->y && y < r->y + r->h);
}

static song_sample_t *get_valid_sample(int sample_id)
{
	if (!current_song || sample_id < 1 || sample_id >= MAX_SAMPLES)
		return NULL;
	return &current_song->samples[sample_id];
}

static void clamp_fx_local(steroid_sample_fx_t *fx)
{
	if (!fx)
		return;
	fx->echo_taps &= 0x0Fu;
	if (fx->db_fms_mode > STEROID_DB_SLOW)
		fx->db_fms_mode = STEROID_DB_MED;
	fx->pitch_semitones = (int16_t)CLAMP(fx->pitch_semitones, -24, 24);
	fx->pitch_cents     = (int16_t)CLAMP(fx->pitch_cents, -100, 100);
	if (fx->pitch_target_sec <= 0.0f)
		fx->pitch_target_sec = 0.0f;
	else
		fx->pitch_target_sec = CLAMP(fx->pitch_target_sec, 0.02f, 60.0f);

	fx->eq_low_db  = CLAMP(fx->eq_low_db,  -12.0f, 12.0f);
	fx->eq_mid_db  = CLAMP(fx->eq_mid_db,  -12.0f, 12.0f);
	fx->eq_hi_db   = CLAMP(fx->eq_hi_db,   -12.0f, 12.0f);

	fx->db_comp    = CLAMP(fx->db_comp,    0.0f, 100.0f);
	fx->db_make_db = CLAMP(fx->db_make_db, -12.0f, 24.0f);

	fx->echo_mix      = CLAMP(fx->echo_mix,      0.0f, 100.0f);
	fx->echo_delay_ms = CLAMP(fx->echo_delay_ms, 10.0f, 1500.0f);
	fx->echo_fbk      = CLAMP(fx->echo_fbk,      0.0f, 95.0f);
	fx->echo_spread   = CLAMP(fx->echo_spread,   0.0f, 100.0f);
	fx->echo_drive    = CLAMP(fx->echo_drive,    0.0f, 100.0f);
	fx->echo_mod      = CLAMP(fx->echo_mod,      0.0f, 100.0f);
	fx->echo_diff     = CLAMP(fx->echo_diff,     0.0f, 100.0f);
	fx->echo_eq       = CLAMP(fx->echo_eq,       0.0f, 100.0f);

	fx->rev_mix         = CLAMP(fx->rev_mix,         0.0f, 100.0f);
	fx->rev_predelay_ms = CLAMP(fx->rev_predelay_ms, 0.0f, 200.0f);
	fx->rev_decay_sec   = CLAMP(fx->rev_decay_sec,   0.2f, 12.0f);
	fx->rev_damp        = CLAMP(fx->rev_damp,        0.0f, 100.0f);
	fx->rev_shape       = CLAMP(fx->rev_shape,       0.0f, 100.0f);
	fx->rev_diff        = CLAMP(fx->rev_diff,        0.0f, 100.0f);
	fx->rev_mod         = CLAMP(fx->rev_mod,         0.0f, 100.0f);
	fx->rev_eq          = CLAMP(fx->rev_eq,          0.0f, 100.0f);

	steroid_fx_clamp(fx);
}

static void flash_ctrl_readout(int ctrl_id, const song_sample_t *smp)
{
	char buf[64];
	steroid_ui_format_readout(ctrl_id, smp, buf, sizeof(buf));
	if (buf[0])
		status_text_flash("%s", buf);
}

static int hit_test_ctrl(steroid_ui_state_t *st, int mx, int my, int sample_id)
{
	if (st->rects[STEROID_CTRL_EQ_LOW].w <= 0)
		steroid_ui_draw_rack(sample_id > 0 ? sample_id : 1);

	for (int id = 1; id < STEROID_CTRL_COUNT; id++) {
		if (rect_contains(&st->rects[id], mx, my))
			return id;
	}

	/* Also allow clicking KEEP FORMANT / WRAP label text */
	if (mx >= 291 && mx <= 351 && my >= 324 && my <= 331)
		return STEROID_CTRL_PITCH_FORMANT;
	if (mx >= 365 && mx <= 387 && my >= 324 && my <= 331)
		return STEROID_CTRL_PITCH_WRAP;

	return STEROID_CTRL_NONE;
}

static bool is_knob_ctrl(int ctrl_id)
{
	return (ctrl_id >= STEROID_CTRL_EQ_LOW && ctrl_id <= STEROID_CTRL_REV_EQ);
}

static bool is_old_slider_ctrl(int ctrl_id)
{
	return (ctrl_id == STEROID_CTRL_OLD_DV
		|| ctrl_id == STEROID_CTRL_OLD_GV
		|| ctrl_id == STEROID_CTRL_OLD_DP
		|| ctrl_id == STEROID_CTRL_OLD_VS
		|| ctrl_id == STEROID_CTRL_OLD_VD
		|| ctrl_id == STEROID_CTRL_OLD_VR);
}

static double knob_get_norm(int ctrl_id, const steroid_sample_fx_t *fx)
{
	switch (ctrl_id) {
	case STEROID_CTRL_EQ_LOW:  return (fx->eq_low_db + 12.0) / 24.0;
	case STEROID_CTRL_EQ_MID:  return (fx->eq_mid_db + 12.0) / 24.0;
	case STEROID_CTRL_EQ_HI:   return (fx->eq_hi_db  + 12.0) / 24.0;

	case STEROID_CTRL_DB_COMP: return fx->db_comp / 100.0;
	case STEROID_CTRL_DB_FMS:
		return (fx->db_fms_mode == STEROID_DB_FAST) ? 0.0
			: (fx->db_fms_mode == STEROID_DB_SLOW) ? 1.0 : 0.5;
	case STEROID_CTRL_DB_MAKE: return (fx->db_make_db + 12.0) / 36.0;

	case STEROID_CTRL_ECHO_MX:  return fx->echo_mix / 100.0;
	case STEROID_CTRL_ECHO_DEL: return (fx->echo_delay_ms - 10.0) / 1490.0;
	case STEROID_CTRL_ECHO_FBK: return fx->echo_fbk / 95.0;
	case STEROID_CTRL_ECHO_SPR: return fx->echo_spread / 100.0;
	case STEROID_CTRL_ECHO_DRV: return fx->echo_drive / 100.0;
	case STEROID_CTRL_ECHO_MOD: return fx->echo_mod / 100.0;
	case STEROID_CTRL_ECHO_DIF: return fx->echo_diff / 100.0;
	case STEROID_CTRL_ECHO_EQ:  return fx->echo_eq / 100.0;

	case STEROID_CTRL_REV_MX:  return fx->rev_mix / 100.0;
	case STEROID_CTRL_REV_PRD: return fx->rev_predelay_ms / 200.0;
	case STEROID_CTRL_REV_DEC: return (fx->rev_decay_sec - 0.2) / 11.8;
	case STEROID_CTRL_REV_DMP: return fx->rev_damp / 100.0;
	case STEROID_CTRL_REV_SHP: return fx->rev_shape / 100.0;
	case STEROID_CTRL_REV_DIF: return fx->rev_diff / 100.0;
	case STEROID_CTRL_REV_MOD: return fx->rev_mod / 100.0;
	case STEROID_CTRL_REV_EQ:  return fx->rev_eq / 100.0;
	default: return 0.0;
	}
}

static void knob_set_norm(int ctrl_id, steroid_sample_fx_t *fx, double norm)
{
	norm = CLAMP(norm, 0.0, 1.0);
	switch (ctrl_id) {
	case STEROID_CTRL_EQ_LOW:  fx->eq_low_db = (float)(norm * 24.0 - 12.0); break;
	case STEROID_CTRL_EQ_MID:  fx->eq_mid_db = (float)(norm * 24.0 - 12.0); break;
	case STEROID_CTRL_EQ_HI:   fx->eq_hi_db  = (float)(norm * 24.0 - 12.0); break;

	case STEROID_CTRL_DB_COMP: fx->db_comp = (float)(norm * 100.0); break;
	case STEROID_CTRL_DB_FMS:
		if (norm < 0.3333)
			fx->db_fms_mode = STEROID_DB_FAST;
		else if (norm > 0.6667)
			fx->db_fms_mode = STEROID_DB_SLOW;
		else
			fx->db_fms_mode = STEROID_DB_MED;
		break;
	case STEROID_CTRL_DB_MAKE: fx->db_make_db = (float)(norm * 36.0 - 12.0); break;

	case STEROID_CTRL_ECHO_MX:  fx->echo_mix      = (float)(norm * 100.0); break;
	case STEROID_CTRL_ECHO_DEL: fx->echo_delay_ms = (float)(10.0 + norm * 1490.0); break;
	case STEROID_CTRL_ECHO_FBK: fx->echo_fbk      = (float)(norm * 95.0); break;
	case STEROID_CTRL_ECHO_SPR: fx->echo_spread   = (float)(norm * 100.0); break;
	case STEROID_CTRL_ECHO_DRV: fx->echo_drive    = (float)(norm * 100.0); break;
	case STEROID_CTRL_ECHO_MOD: fx->echo_mod      = (float)(norm * 100.0); break;
	case STEROID_CTRL_ECHO_DIF: fx->echo_diff     = (float)(norm * 100.0); break;
	case STEROID_CTRL_ECHO_EQ:  fx->echo_eq       = (float)(norm * 100.0); break;

	case STEROID_CTRL_REV_MX:  fx->rev_mix         = (float)(norm * 100.0); break;
	case STEROID_CTRL_REV_PRD: fx->rev_predelay_ms = (float)(norm * 200.0); break;
	case STEROID_CTRL_REV_DEC: fx->rev_decay_sec   = (float)(0.2 + norm * 11.8); break;
	case STEROID_CTRL_REV_DMP: fx->rev_damp        = (float)(norm * 100.0); break;
	case STEROID_CTRL_REV_SHP: fx->rev_shape       = (float)(norm * 100.0); break;
	case STEROID_CTRL_REV_DIF: fx->rev_diff        = (float)(norm * 100.0); break;
	case STEROID_CTRL_REV_MOD: fx->rev_mod         = (float)(norm * 100.0); break;
	case STEROID_CTRL_REV_EQ:  fx->rev_eq          = (float)(norm * 100.0); break;
	default: break;
	}
	clamp_fx_local(fx);
}

static double old_slider_get_norm(int ctrl_id, const song_sample_t *smp)
{
	switch (ctrl_id) {
	case STEROID_CTRL_OLD_DV: return MIN(smp->volume / 4u, 64u) / 64.0;
	case STEROID_CTRL_OLD_GV: return MIN(smp->global_volume, 64u) / 64.0;
	case STEROID_CTRL_OLD_DP: return MIN(smp->panning, 256u) / 256.0;
	case STEROID_CTRL_OLD_VS: return MIN(smp->vib_speed, 64u) / 64.0;
	case STEROID_CTRL_OLD_VD: return MIN(smp->vib_depth, 32u) / 32.0;
	case STEROID_CTRL_OLD_VR: return MIN(smp->vib_rate, 255u) / 255.0;
	default: return 0.0;
	}
}

static void old_slider_set_norm(int ctrl_id, song_sample_t *smp, int sample_id, double norm)
{
	norm = CLAMP(norm, 0.0, 1.0);
	song_lock_audio();
	switch (ctrl_id) {
	case STEROID_CTRL_OLD_DV:
		smp->volume = (uint32_t)CLAMP((int)lround(norm * 64.0), 0, 64) * 4u;
		break;
	case STEROID_CTRL_OLD_GV:
		smp->global_volume = (uint32_t)CLAMP((int)lround(norm * 64.0), 0, 64);
		if (smp->global_volume > 0)
			smp->flags &= ~CHN_MUTE;
		break;
	case STEROID_CTRL_OLD_DP:
		smp->flags |= CHN_PANNING;
		smp->panning = (uint32_t)CLAMP((int)lround(norm * 64.0), 0, 64) * 4u;
		break;
	case STEROID_CTRL_OLD_VS:
		smp->vib_speed = (uint32_t)CLAMP((int)lround(norm * 64.0), 0, 64);
		break;
	case STEROID_CTRL_OLD_VD:
		smp->vib_depth = (uint32_t)CLAMP((int)lround(norm * 32.0), 0, 32);
		break;
	case STEROID_CTRL_OLD_VR:
		smp->vib_rate = (uint32_t)CLAMP((int)lround(norm * 255.0), 0, 255);
		break;
	default:
		break;
	}
	song_update_playing_sample(sample_id);
	song_unlock_audio();
}

static void request_pitch_update(song_sample_t *smp, int sample_id)
{
	smp->steroid_fx.revision++;
	clamp_fx_local(&smp->steroid_fx);
	steroid_pitch_request(current_song, (uint32_t)sample_id);
}

static bool ctrl_reset_default(int ctrl_id, song_sample_t *smp, int sample_id)
{
	steroid_sample_fx_t def;
	steroid_fx_init_defaults(&def);

	switch (ctrl_id) {
	case STEROID_CTRL_EQ_LOW:  smp->steroid_fx.eq_low_db = def.eq_low_db; break;
	case STEROID_CTRL_EQ_MID:  smp->steroid_fx.eq_mid_db = def.eq_mid_db; break;
	case STEROID_CTRL_EQ_HI:   smp->steroid_fx.eq_hi_db  = def.eq_hi_db;  break;

	case STEROID_CTRL_DB_COMP: smp->steroid_fx.db_comp     = def.db_comp; break;
	case STEROID_CTRL_DB_FMS:  smp->steroid_fx.db_fms_mode = def.db_fms_mode; break;
	case STEROID_CTRL_DB_MAKE: smp->steroid_fx.db_make_db  = def.db_make_db; break;

	case STEROID_CTRL_ECHO_MX:  smp->steroid_fx.echo_mix      = def.echo_mix; break;
	case STEROID_CTRL_ECHO_DEL: smp->steroid_fx.echo_delay_ms = def.echo_delay_ms; break;
	case STEROID_CTRL_ECHO_FBK: smp->steroid_fx.echo_fbk      = def.echo_fbk; break;
	case STEROID_CTRL_ECHO_SPR: smp->steroid_fx.echo_spread   = def.echo_spread; break;
	case STEROID_CTRL_ECHO_DRV: smp->steroid_fx.echo_drive    = def.echo_drive; break;
	case STEROID_CTRL_ECHO_MOD: smp->steroid_fx.echo_mod      = def.echo_mod; break;
	case STEROID_CTRL_ECHO_DIF: smp->steroid_fx.echo_diff     = def.echo_diff; break;
	case STEROID_CTRL_ECHO_EQ:  smp->steroid_fx.echo_eq       = def.echo_eq; break;

	case STEROID_CTRL_REV_MX:  smp->steroid_fx.rev_mix         = def.rev_mix; break;
	case STEROID_CTRL_REV_PRD: smp->steroid_fx.rev_predelay_ms = def.rev_predelay_ms; break;
	case STEROID_CTRL_REV_DEC: smp->steroid_fx.rev_decay_sec   = def.rev_decay_sec; break;
	case STEROID_CTRL_REV_DMP: smp->steroid_fx.rev_damp        = def.rev_damp; break;
	case STEROID_CTRL_REV_SHP: smp->steroid_fx.rev_shape       = def.rev_shape; break;
	case STEROID_CTRL_REV_DIF: smp->steroid_fx.rev_diff        = def.rev_diff; break;
	case STEROID_CTRL_REV_MOD: smp->steroid_fx.rev_mod         = def.rev_mod; break;
	case STEROID_CTRL_REV_EQ:  smp->steroid_fx.rev_eq          = def.rev_eq; break;

	case STEROID_CTRL_PITCH_TO_BOX:
		smp->steroid_fx.pitch_target_sec = 0.0f;
		request_pitch_update(smp, sample_id);
		break;
	case STEROID_CTRL_PITCH_CENTS_BOX:
		smp->steroid_fx.pitch_cents = 0;
		request_pitch_update(smp, sample_id);
		break;
	case STEROID_CTRL_PITCH_SEMI_BOX:
		smp->steroid_fx.pitch_semitones = 0;
		request_pitch_update(smp, sample_id);
		break;

	case STEROID_CTRL_OLD_DV:
		song_lock_audio();
		smp->volume = 64 * 4;
		song_update_playing_sample(sample_id);
		song_unlock_audio();
		break;
	case STEROID_CTRL_OLD_GV:
		song_lock_audio();
		smp->global_volume = 64;
		smp->flags &= ~CHN_MUTE;
		song_update_playing_sample(sample_id);
		song_unlock_audio();
		break;
	case STEROID_CTRL_OLD_DP:
		song_lock_audio();
		smp->flags |= CHN_PANNING;
		smp->panning = 128;
		song_update_playing_sample(sample_id);
		song_unlock_audio();
		break;
	case STEROID_CTRL_OLD_VS:
		song_lock_audio();
		smp->vib_speed = 0;
		song_update_playing_sample(sample_id);
		song_unlock_audio();
		break;
	case STEROID_CTRL_OLD_VD:
		song_lock_audio();
		smp->vib_depth = 0;
		song_update_playing_sample(sample_id);
		song_unlock_audio();
		break;
	case STEROID_CTRL_OLD_VR:
		song_lock_audio();
		smp->vib_rate = 0;
		song_update_playing_sample(sample_id);
		song_unlock_audio();
		break;
	default:
		return false;
	}

	clamp_fx_local(&smp->steroid_fx);
	flash_ctrl_readout(ctrl_id, smp);
	status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
	return true;
}

static void begin_inline_edit(steroid_ui_state_t *st, const song_sample_t *smp, int field)
{
	st->edit_field = field;
	st->edit_buf[0] = '\0';
	st->edit_len = 0;
	g_edit_replace_all = true;

	if (field == STEROID_EDIT_TO) {
		double orig = steroid_sample_orig_duration_sec(smp);
		double val = (smp->steroid_fx.pitch_target_sec > 0.0f)
			? (double)smp->steroid_fx.pitch_target_sec : orig;
		snprintf(st->edit_buf, sizeof(st->edit_buf), "%.4f", val);
	} else if (field == STEROID_EDIT_CENTS) {
		snprintf(st->edit_buf, sizeof(st->edit_buf), "%d", (int)smp->steroid_fx.pitch_cents);
	} else if (field == STEROID_EDIT_SEMI) {
		snprintf(st->edit_buf, sizeof(st->edit_buf), "%d", (int)smp->steroid_fx.pitch_semitones);
	}
	st->edit_len = (int)strlen(st->edit_buf);

	/* Ensure Schism textentry widgets (e.g. Filename) won't steal SDL TEXTINPUT */
	if (status.current_page == PAGE_SAMPLE_LIST && widgets && selected_widget && total_widgets)
		widget_change_focus_to(0);

	status.flags |= NEED_UPDATE;
}

static void commit_inline_edit(steroid_ui_state_t *st, song_sample_t *smp, int sample_id)
{
	int field = st->edit_field;
	if (field == STEROID_EDIT_NONE)
		return;

	if (st->edit_len > 0) {
		if (field == STEROID_EDIT_TO) {
			double v = strtod(st->edit_buf, NULL);
			if (v <= 0.0) {
				smp->steroid_fx.pitch_target_sec = 0.0f;
			} else {
				double orig = steroid_sample_orig_duration_sec(smp);
				if (orig > 0.0 && fabs(v - orig) < 0.0001)
					smp->steroid_fx.pitch_target_sec = 0.0f;
				else
					smp->steroid_fx.pitch_target_sec = (float)CLAMP(v, 0.02, 60.0);
			}
			flash_ctrl_readout(STEROID_CTRL_PITCH_TO_BOX, smp);
		} else if (field == STEROID_EDIT_CENTS) {
			long v = strtol(st->edit_buf, NULL, 10);
			smp->steroid_fx.pitch_cents = (int16_t)CLAMP(v, -100, 100);
			flash_ctrl_readout(STEROID_CTRL_PITCH_CENTS_BOX, smp);
		} else if (field == STEROID_EDIT_SEMI) {
			long v = strtol(st->edit_buf, NULL, 10);
			smp->steroid_fx.pitch_semitones = (int16_t)CLAMP(v, -24, 24);
			flash_ctrl_readout(STEROID_CTRL_PITCH_SEMI_BOX, smp);
		}
		request_pitch_update(smp, sample_id);
		status.flags |= SONG_NEEDS_SAVE;
	}

	st->edit_field = STEROID_EDIT_NONE;
	st->edit_buf[0] = '\0';
	st->edit_len = 0;
	g_edit_replace_all = false;
	status.flags |= NEED_UPDATE;
}

static void step_pitch_ctrl(int ctrl_id, song_sample_t *smp, int sample_id, int dir, bool fine)
{
	steroid_sample_fx_t *fx = &smp->steroid_fx;
	switch (ctrl_id) {
	case STEROID_CTRL_PITCH_TO_BOX:
	case STEROID_CTRL_PITCH_TO_UP:
	case STEROID_CTRL_PITCH_TO_DN: {
		double orig = steroid_sample_orig_duration_sec(smp);
		double cur = (fx->pitch_target_sec > 0.0f) ? (double)fx->pitch_target_sec
			: (orig > 0.0 ? orig : 1.0);
		double step = fine ? 0.01 : 0.05;
		fx->pitch_target_sec = (float)CLAMP(cur + dir * step, 0.02, 60.0);
		break;
	}
	case STEROID_CTRL_PITCH_CENTS_BOX:
	case STEROID_CTRL_PITCH_CENTS_UP:
	case STEROID_CTRL_PITCH_CENTS_DN: {
		int step = fine ? 1 : 5;
		fx->pitch_cents = (int16_t)CLAMP((int)fx->pitch_cents + dir * step, -100, 100);
		break;
	}
	case STEROID_CTRL_PITCH_SEMI_BOX:
	case STEROID_CTRL_PITCH_SEMI_UP:
	case STEROID_CTRL_PITCH_SEMI_DN:
		fx->pitch_semitones = (int16_t)CLAMP((int)fx->pitch_semitones + dir, -24, 24);
		break;
	default:
		return;
	}
	request_pitch_update(smp, sample_id);
	flash_ctrl_readout(ctrl_id, smp);
	status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
}

static int parse_key_char(const struct key_event *k)
{
	if (k->sym >= SCHISM_KEYSYM_0 && k->sym <= SCHISM_KEYSYM_9)
		return '0' + (int)(k->sym - SCHISM_KEYSYM_0);
	if (k->sym >= SCHISM_KEYSYM_KP_1 && k->sym <= SCHISM_KEYSYM_KP_9)
		return '1' + (int)(k->sym - SCHISM_KEYSYM_KP_1);
	if (k->sym == SCHISM_KEYSYM_KP_0)
		return '0';
	if (k->sym == SCHISM_KEYSYM_PERIOD || k->sym == SCHISM_KEYSYM_KP_PERIOD)
		return '.';
	if (k->sym == SCHISM_KEYSYM_MINUS || k->sym == SCHISM_KEYSYM_KP_MINUS)
		return '-';
	if (k->sym == SCHISM_KEYSYM_PLUS || k->sym == SCHISM_KEYSYM_KP_PLUS)
		return '+';
	if (k->text && k->text[0] && !k->text[1]) {
		char ch = k->text[0];
		if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+')
			return (unsigned char)ch;
	}
	return 0;
}

static int handle_inline_edit_key(steroid_ui_state_t *st, struct key_event *k,
	song_sample_t *smp, int sample_id)
{
	/* Never intercept F1-F12 */
	if (k->sym >= SCHISM_KEYSYM_F1 && k->sym <= SCHISM_KEYSYM_F12)
		return 0;

	if (k->sym == SCHISM_KEYSYM_ESCAPE) {
		if (k->state == KEY_PRESS) {
			st->edit_field = STEROID_EDIT_NONE;
			st->edit_buf[0] = '\0';
			st->edit_len = 0;
			g_edit_replace_all = false;
			status.flags |= NEED_UPDATE;
		}
		return 1;
	}

	if (k->sym == SCHISM_KEYSYM_RETURN || k->sym == SCHISM_KEYSYM_KP_ENTER) {
		if (k->state == KEY_PRESS)
			commit_inline_edit(st, smp, sample_id);
		return 1;
	}

	if (k->sym == SCHISM_KEYSYM_BACKSPACE) {
		if (k->state == KEY_PRESS) {
			g_edit_replace_all = false;
			if (st->edit_len > 0) {
				st->edit_buf[--st->edit_len] = '\0';
				status.flags |= NEED_UPDATE;
			}
		}
		return 1;
	}

	int ch = parse_key_char(k);
	if (ch != 0) {
		if (k->state == KEY_RELEASE)
			return 1;

		if (g_edit_replace_all) {
			st->edit_buf[0] = '\0';
			st->edit_len = 0;
			g_edit_replace_all = false;
		}

		if (ch == '.') {
			if (st->edit_field != STEROID_EDIT_TO || strchr(st->edit_buf, '.') != NULL)
				return 1;
		} else if (ch == '-' || ch == '+') {
			if (st->edit_field == STEROID_EDIT_TO)
				return 1;
			if (st->edit_len != 0)
				return 1;
			if (ch == '+')
				return 1;
		}

		if (st->edit_len < 12) {
			st->edit_buf[st->edit_len++] = (char)ch;
			st->edit_buf[st->edit_len] = '\0';
			status.flags |= NEED_UPDATE;
		}
		return 1;
	}

	return 0;
}

/* --------------------------------------------------------------------- */

void steroid_ui_on_hover(uint32_t fx, uint32_t fy)
{
	steroid_ui_state_t *st = steroid_ui_get_state();

	if (status.dialog_type != DIALOG_NONE) {
		if (st->hover_ctrl != STEROID_CTRL_NONE || st->tooltip_visible) {
			st->hover_ctrl = STEROID_CTRL_NONE;
			st->tooltip_visible = false;
			st->tooltip_ctrl = STEROID_CTRL_NONE;
			status.flags |= NEED_UPDATE;
		}
		return;
	}

	if (st->active_ctrl != STEROID_CTRL_NONE) {
		st->tooltip_ctrl = st->active_ctrl;
		st->tooltip_visible = true;
		return;
	}

	int sample_id = (st->sample_id > 0) ? st->sample_id : sample_get_current();
	int new_hover = hit_test_ctrl(st, (int)fx, (int)fy, sample_id);

	if (new_hover != st->hover_ctrl) {
		st->hover_ctrl = new_hover;
		if (new_hover != STEROID_CTRL_NONE) {
			st->tooltip_ctrl = new_hover;
			st->tooltip_visible = true;
		} else {
			st->tooltip_visible = false;
			st->tooltip_ctrl = STEROID_CTRL_NONE;
		}
		status.flags |= NEED_UPDATE;
	}
}

int steroid_ui_handle_key(struct key_event *k, int sample_id)
{
	steroid_ui_state_t *st = steroid_ui_get_state();
	song_sample_t *smp = get_valid_sample(sample_id);

	if (!k || !smp)
		return 0;

	if (status.dialog_type != DIALOG_NONE) {
		st->active_ctrl = STEROID_CTRL_NONE;
		return 0;
	}

	/* Keyboard events: strict F3 non-interference unless inline-editing Pitch Shift */
	if (k->mouse == MOUSE_NONE) {
		if (k->sym >= SCHISM_KEYSYM_F1 && k->sym <= SCHISM_KEYSYM_F12)
			return 0;
		if (st->edit_field == STEROID_EDIT_NONE)
			return 0;
		return handle_inline_edit_key(st, k, smp, sample_id);
	}

	int mx = (int)k->fx;
	int my = (int)k->fy;
	bool fine = !!((k->mod | status.keymod) & SCHISM_KEYMOD_SHIFT);

	/* Double-click reset (emitted on KEY_RELEASE by main.c, or directly by tests) */
	if (k->mouse == MOUSE_DBLCLICK && k->mouse_button == MOUSE_BUTTON_LEFT) {
		int target = hit_test_ctrl(st, mx, my, sample_id);
		if (target == STEROID_CTRL_NONE && st->active_ctrl != STEROID_CTRL_NONE)
			target = st->active_ctrl;
		st->active_ctrl = STEROID_CTRL_NONE;
		if (target != STEROID_CTRL_NONE && ctrl_reset_default(target, smp, sample_id)) {
			if (st->edit_field != STEROID_EDIT_NONE) {
				st->edit_field = STEROID_EDIT_NONE;
				st->edit_buf[0] = '\0';
				st->edit_len = 0;
				g_edit_replace_all = false;
			}
			st->tooltip_ctrl = target;
			st->tooltip_visible = true;
			return 1;
		}
		if (rect_contains(&st->rack_rect, mx, my))
			return 1;
		return 0;
	}

	/* Active drag / button release handling */
	if (st->active_ctrl != STEROID_CTRL_NONE) {
		int act = st->active_ctrl;
		if (k->state == KEY_DRAG && k->mouse == MOUSE_CLICK && k->mouse_button == MOUSE_BUTTON_LEFT) {
			if (is_knob_ctrl(act)) {
				double sweep = fine ? 440.0 : 110.0;
				double delta = (double)(st->drag_start_y - my) / sweep;
				double norm = CLAMP(st->drag_start_val + delta, 0.0, 1.0);
				knob_set_norm(act, &smp->steroid_fx, norm);
				flash_ctrl_readout(act, smp);
				st->tooltip_ctrl = act;
				st->tooltip_visible = true;
				status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
			} else if (is_old_slider_ctrl(act)) {
				const steroid_rect_t *r = &st->rects[act];
				double norm;
				if (fine) {
					norm = CLAMP(st->drag_start_val + (double)(mx - st->drag_start_x) / 200.0, 0.0, 1.0);
				} else {
					int span = MAX(1, r->w - 11);
					norm = CLAMP((double)(mx - (r->x + 5)) / (double)span, 0.0, 1.0);
				}
				old_slider_set_norm(act, smp, sample_id, norm);
				flash_ctrl_readout(act, smp);
				st->tooltip_ctrl = act;
				st->tooltip_visible = true;
				status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
			}
			return 1;
		}
		if (k->state == KEY_RELEASE) {
			st->active_ctrl = STEROID_CTRL_NONE;
			st->hover_ctrl = hit_test_ctrl(st, mx, my, sample_id);
			if (st->hover_ctrl != STEROID_CTRL_NONE) {
				st->tooltip_ctrl = st->hover_ctrl;
				st->tooltip_visible = true;
			} else {
				st->tooltip_visible = false;
			}
			status.flags |= NEED_UPDATE;
			return 1;
		}
	}

	/* Mouse wheel stepping */
	if (k->mouse == MOUSE_SCROLL_UP || k->mouse == MOUSE_SCROLL_DOWN) {
		int ctrl = hit_test_ctrl(st, mx, my, sample_id);
		int dir = (k->mouse == MOUSE_SCROLL_UP) ? 1 : -1;
		if (ctrl == STEROID_CTRL_NONE)
			return 0;

		if (is_knob_ctrl(ctrl)) {
			if (ctrl == STEROID_CTRL_DB_FMS) {
				int m = CLAMP((int)smp->steroid_fx.db_fms_mode + dir,
					STEROID_DB_FAST, STEROID_DB_SLOW);
				smp->steroid_fx.db_fms_mode = (uint8_t)m;
			} else {
				double step = fine ? 0.01 : 0.04;
				double norm = knob_get_norm(ctrl, &smp->steroid_fx) + dir * step;
				knob_set_norm(ctrl, &smp->steroid_fx, norm);
			}
			flash_ctrl_readout(ctrl, smp);
			st->tooltip_ctrl = ctrl;
			st->tooltip_visible = true;
			status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
			return 1;
		}

		if (is_old_slider_ctrl(ctrl)) {
			double step = fine ? (1.0 / 64.0) : (4.0 / 64.0);
			if (ctrl == STEROID_CTRL_OLD_VD)
				step = 1.0 / 32.0;
			else if (ctrl == STEROID_CTRL_OLD_VR)
				step = fine ? (1.0 / 255.0) : (8.0 / 255.0);
			double norm = old_slider_get_norm(ctrl, smp) + dir * step;
			old_slider_set_norm(ctrl, smp, sample_id, norm);
			flash_ctrl_readout(ctrl, smp);
			st->tooltip_ctrl = ctrl;
			st->tooltip_visible = true;
			status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
			return 1;
		}

		if (ctrl >= STEROID_CTRL_PITCH_TO_BOX && ctrl <= STEROID_CTRL_PITCH_SEMI_DN) {
			step_pitch_ctrl(ctrl, smp, sample_id, dir, fine);
			st->tooltip_ctrl = ctrl;
			st->tooltip_visible = true;
			return 1;
		}

		return 1;
	}

	/* Mouse click press */
	if (k->mouse == MOUSE_CLICK && k->state == KEY_PRESS) {
		int ctrl = hit_test_ctrl(st, mx, my, sample_id);

		if (st->edit_field != STEROID_EDIT_NONE) {
			int cur_box = (st->edit_field == STEROID_EDIT_TO) ? STEROID_CTRL_PITCH_TO_BOX
				: (st->edit_field == STEROID_EDIT_CENTS) ? STEROID_CTRL_PITCH_CENTS_BOX
				: STEROID_CTRL_PITCH_SEMI_BOX;
			if (ctrl != cur_box)
				commit_inline_edit(st, smp, sample_id);
		}

		if (ctrl == STEROID_CTRL_NONE) {
			if (rect_contains(&st->rack_rect, mx, my))
				return 1;
			return 0;
		}

		if (k->mouse_button == MOUSE_BUTTON_RIGHT) {
			ctrl_reset_default(ctrl, smp, sample_id);
			return 1;
		}

		if (k->mouse_button != MOUSE_BUTTON_LEFT)
			return 1;

		switch (ctrl) {
		case STEROID_CTRL_BYPASS_EQ:
			smp->steroid_fx.bypass_flags ^= STEROID_BYPASS_EQ;
			break;
		case STEROID_CTRL_BYPASS_DB:
			smp->steroid_fx.bypass_flags ^= STEROID_BYPASS_DB;
			break;
		case STEROID_CTRL_BYPASS_PITCH:
			smp->steroid_fx.bypass_flags ^= STEROID_BYPASS_PITCH;
			request_pitch_update(smp, sample_id);
			break;
		case STEROID_CTRL_BYPASS_ECHO:
			smp->steroid_fx.bypass_flags ^= STEROID_BYPASS_ECHO;
			break;
		case STEROID_CTRL_BYPASS_REV:
			smp->steroid_fx.bypass_flags ^= STEROID_BYPASS_REV;
			break;

		case STEROID_CTRL_TAP_A: smp->steroid_fx.echo_taps ^= STEROID_TAP_A; break;
		case STEROID_CTRL_TAP_B: smp->steroid_fx.echo_taps ^= STEROID_TAP_B; break;
		case STEROID_CTRL_TAP_C: smp->steroid_fx.echo_taps ^= STEROID_TAP_C; break;
		case STEROID_CTRL_TAP_D: smp->steroid_fx.echo_taps ^= STEROID_TAP_D; break;

		case STEROID_CTRL_PITCH_TO_UP:
		case STEROID_CTRL_PITCH_CENTS_UP:
		case STEROID_CTRL_PITCH_SEMI_UP:
			st->active_ctrl = ctrl;
			step_pitch_ctrl(ctrl, smp, sample_id, 1, fine);
			st->tooltip_ctrl = ctrl;
			st->tooltip_visible = true;
			return 1;
		case STEROID_CTRL_PITCH_TO_DN:
		case STEROID_CTRL_PITCH_CENTS_DN:
		case STEROID_CTRL_PITCH_SEMI_DN:
			st->active_ctrl = ctrl;
			step_pitch_ctrl(ctrl, smp, sample_id, -1, fine);
			st->tooltip_ctrl = ctrl;
			st->tooltip_visible = true;
			return 1;

		case STEROID_CTRL_PITCH_TO_BOX:
			begin_inline_edit(st, smp, STEROID_EDIT_TO);
			return 1;
		case STEROID_CTRL_PITCH_CENTS_BOX:
			begin_inline_edit(st, smp, STEROID_EDIT_CENTS);
			return 1;
		case STEROID_CTRL_PITCH_SEMI_BOX:
			begin_inline_edit(st, smp, STEROID_EDIT_SEMI);
			return 1;

		case STEROID_CTRL_PITCH_FORMANT:
			smp->steroid_fx.pitch_keep_formant = !smp->steroid_fx.pitch_keep_formant;
			request_pitch_update(smp, sample_id);
			break;
		case STEROID_CTRL_PITCH_WRAP:
			smp->steroid_fx.pitch_wrap_loop = !smp->steroid_fx.pitch_wrap_loop;
			request_pitch_update(smp, sample_id);
			break;

		case STEROID_CTRL_OLD_DP_LABEL:
			song_lock_audio();
			smp->flags ^= CHN_PANNING;
			song_update_playing_sample(sample_id);
			song_unlock_audio();
			break;
		case STEROID_CTRL_OLD_VW_SINE:
			song_lock_audio();
			smp->vib_type = VIB_SINE;
			song_update_playing_sample(sample_id);
			song_unlock_audio();
			break;
		case STEROID_CTRL_OLD_VW_RAMP:
			song_lock_audio();
			smp->vib_type = VIB_RAMP_DOWN;
			song_update_playing_sample(sample_id);
			song_unlock_audio();
			break;
		case STEROID_CTRL_OLD_VW_SQUARE:
			song_lock_audio();
			smp->vib_type = VIB_SQUARE;
			song_update_playing_sample(sample_id);
			song_unlock_audio();
			break;
		case STEROID_CTRL_OLD_VW_RND:
			song_lock_audio();
			smp->vib_type = VIB_RANDOM;
			song_update_playing_sample(sample_id);
			song_unlock_audio();
			break;

		default:
			if (is_knob_ctrl(ctrl)) {
				st->active_ctrl = ctrl;
				st->drag_start_x = mx;
				st->drag_start_y = my;
				st->drag_start_val = knob_get_norm(ctrl, &smp->steroid_fx);
				st->tooltip_ctrl = ctrl;
				st->tooltip_visible = true;
				flash_ctrl_readout(ctrl, smp);
				status.flags |= NEED_UPDATE;
				return 1;
			}
			if (is_old_slider_ctrl(ctrl)) {
				const steroid_rect_t *r = &st->rects[ctrl];
				int span = MAX(1, r->w - 11);
				double norm = CLAMP((double)(mx - (r->x + 5)) / (double)span, 0.0, 1.0);
				old_slider_set_norm(ctrl, smp, sample_id, norm);
				st->active_ctrl = ctrl;
				st->drag_start_x = mx;
				st->drag_start_y = my;
				st->drag_start_val = old_slider_get_norm(ctrl, smp);
				st->tooltip_ctrl = ctrl;
				st->tooltip_visible = true;
				flash_ctrl_readout(ctrl, smp);
				status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
				return 1;
			}
			break;
		}

		clamp_fx_local(&smp->steroid_fx);
		flash_ctrl_readout(ctrl, smp);
		st->tooltip_ctrl = ctrl;
		st->tooltip_visible = true;
		status.flags |= NEED_UPDATE | SONG_NEEDS_SAVE;
		return 1;
	}

	/* Handle stray KEY_RELEASE inside rack even if active_ctrl was already cleared */
	if (k->mouse == MOUSE_CLICK && k->state == KEY_RELEASE) {
		if (rect_contains(&st->rack_rect, mx, my))
			return 1;
	}

	return 0;
}
