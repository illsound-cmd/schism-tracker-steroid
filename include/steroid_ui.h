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

#ifndef SCHISM_STEROID_UI_H_
#define SCHISM_STEROID_UI_H_

#include "steroid.h"

struct key_event;

/* Extended VGA palette indices (24..55) preserved outside waterfall 128..255 */
enum {
	STEROID_COL_PANEL_BG = 24,
	STEROID_COL_BEVEL_HI = 25,
	STEROID_COL_BEVEL_LO = 26,
	STEROID_COL_BEVEL_INNER = 27,
	STEROID_COL_INK_DARK = 28,
	STEROID_COL_INK_MUTED = 29,
	STEROID_COL_KNOB_FACE = 30,
	STEROID_COL_KNOB_HI = 31,
	STEROID_COL_KNOB_LO = 32,
	STEROID_COL_KNOB_RIM = 33,
	STEROID_COL_KNOB_HOVER = 34,
	STEROID_COL_KNOB_NEEDLE = 35,
	STEROID_COL_KNOB_TICK = 36,
	STEROID_COL_BYPASS_BG = 37,
	STEROID_COL_BYPASS_TXT = 38,
	STEROID_COL_LCD_BG = 39,
	STEROID_COL_LCD_FOCUS = 40,
	STEROID_COL_VAL_GREEN = 41,
	STEROID_COL_VAL_CREAM = 42,
	STEROID_COL_BTN_BG = 43,
	STEROID_COL_BTN_HOVER = 44,
	STEROID_COL_BTN_ACTIVE = 45,
	STEROID_COL_SLIDER_BG = 46,
	STEROID_COL_SLIDER_THUMB = 47,
	STEROID_COL_TIP_BG = 48,
	STEROID_COL_TIP_BORDER = 49,
	STEROID_COL_TIP_TEXT = 50,
	STEROID_COL_LABEL_MICRO = 51,
};

typedef struct {
	int x, y, w, h;
} steroid_rect_t;

enum steroid_ctrl_id {
	STEROID_CTRL_NONE = 0,

	/* EQ knobs */
	STEROID_CTRL_EQ_LOW,
	STEROID_CTRL_EQ_MID,
	STEROID_CTRL_EQ_HI,

	/* DB knobs */
	STEROID_CTRL_DB_COMP,
	STEROID_CTRL_DB_FMS,
	STEROID_CTRL_DB_MAKE,

	/* ECHO knobs */
	STEROID_CTRL_ECHO_MX,
	STEROID_CTRL_ECHO_DEL,
	STEROID_CTRL_ECHO_FBK,
	STEROID_CTRL_ECHO_SPR,
	STEROID_CTRL_ECHO_DRV,
	STEROID_CTRL_ECHO_MOD,
	STEROID_CTRL_ECHO_DIF,
	STEROID_CTRL_ECHO_EQ,

	/* REV knobs */
	STEROID_CTRL_REV_MX,
	STEROID_CTRL_REV_PRD,
	STEROID_CTRL_REV_DEC,
	STEROID_CTRL_REV_DMP,
	STEROID_CTRL_REV_SHP,
	STEROID_CTRL_REV_DIF,
	STEROID_CTRL_REV_MOD,
	STEROID_CTRL_REV_EQ,

	/* Bypass labels */
	STEROID_CTRL_BYPASS_EQ,
	STEROID_CTRL_BYPASS_DB,
	STEROID_CTRL_BYPASS_PITCH,
	STEROID_CTRL_BYPASS_ECHO,
	STEROID_CTRL_BYPASS_REV,

	/* Echo tap buttons */
	STEROID_CTRL_TAP_A,
	STEROID_CTRL_TAP_B,
	STEROID_CTRL_TAP_C,
	STEROID_CTRL_TAP_D,

	/* Pitch Shift controls */
	STEROID_CTRL_PITCH_TO_BOX,
	STEROID_CTRL_PITCH_TO_UP,
	STEROID_CTRL_PITCH_TO_DN,
	STEROID_CTRL_PITCH_CENTS_BOX,
	STEROID_CTRL_PITCH_CENTS_UP,
	STEROID_CTRL_PITCH_CENTS_DN,
	STEROID_CTRL_PITCH_SEMI_BOX,
	STEROID_CTRL_PITCH_SEMI_UP,
	STEROID_CTRL_PITCH_SEMI_DN,
	STEROID_CTRL_PITCH_FORMANT,
	STEROID_CTRL_PITCH_WRAP,

	/* Old Functions sliders & toggles */
	STEROID_CTRL_OLD_DV,
	STEROID_CTRL_OLD_GV,
	STEROID_CTRL_OLD_DP,
	STEROID_CTRL_OLD_DP_LABEL,
	STEROID_CTRL_OLD_VW_SINE,
	STEROID_CTRL_OLD_VW_RAMP,
	STEROID_CTRL_OLD_VW_SQUARE,
	STEROID_CTRL_OLD_VW_RND,
	STEROID_CTRL_OLD_VS,
	STEROID_CTRL_OLD_VD,
	STEROID_CTRL_OLD_VR,

	STEROID_CTRL_COUNT
};

enum steroid_edit_field {
	STEROID_EDIT_NONE = 0,
	STEROID_EDIT_TO,
	STEROID_EDIT_CENTS,
	STEROID_EDIT_SEMI,
};

typedef struct {
	int sample_id;
	steroid_rect_t rack_rect;
	steroid_rect_t rects[STEROID_CTRL_COUNT];

	int hover_ctrl;
	int active_ctrl; /* currently dragged knob/slider */
	int drag_start_y;
	int drag_start_x;
	double drag_start_val;

	int edit_field;
	char edit_buf[32];
	int edit_len;

	bool tooltip_visible;
	int tooltip_ctrl;
} steroid_ui_state_t;

steroid_ui_state_t *steroid_ui_get_state(void);
void steroid_ui_reset(void);
void steroid_ui_draw_rack(int sample_id);
int steroid_ui_handle_key(struct key_event *k, int sample_id);
void steroid_ui_on_hover(uint32_t fx, uint32_t fy);
void steroid_ui_format_readout(int ctrl_id, const struct song_sample *smp, char *buf, size_t bufsz);

#endif /* SCHISM_STEROID_UI_H_ */
