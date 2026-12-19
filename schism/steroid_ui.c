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
#include "steroid_ui.h"
#include "player/sndfile.h"
#include "song.h"
#include "vgamem.h"
#include "it.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
# define M_PI 3.14159265358979323846
#endif

/* Lower-right F3 DSP rack overlay: cols 36..78, rows 25..48 => 344x192 px */
#define RACK_COL1 36
#define RACK_ROW1 25
#define RACK_COL2 78
#define RACK_ROW2 48

#define RACK_X0 (RACK_COL1 * 8) /* 288 */
#define RACK_Y0 (RACK_ROW1 * 8) /* 200 */
#define RACK_W  ((RACK_COL2 - RACK_COL1 + 1) * 8) /* 344 */
#define RACK_H  ((RACK_ROW2 - RACK_ROW1 + 1) * 8) /* 192 */

static struct vgamem_overlay rack_ovl = {
	RACK_COL1, RACK_ROW1, RACK_COL2, RACK_ROW2,
	NULL, 0, 0, 0,
};
static int rack_ovl_inited = 0;

static steroid_ui_state_t g_ui_state;

steroid_ui_state_t *steroid_ui_get_state(void)
{
	return &g_ui_state;
}

void steroid_ui_reset(void)
{
	g_ui_state.sample_id = 0;
	g_ui_state.hover_ctrl = STEROID_CTRL_NONE;
	g_ui_state.active_ctrl = STEROID_CTRL_NONE;
	g_ui_state.drag_start_x = 0;
	g_ui_state.drag_start_y = 0;
	g_ui_state.drag_start_val = 0.0;
	g_ui_state.edit_field = STEROID_EDIT_NONE;
	g_ui_state.edit_buf[0] = '\0';
	g_ui_state.edit_len = 0;
	g_ui_state.tooltip_visible = false;
	g_ui_state.tooltip_ctrl = STEROID_CTRL_NONE;
}

/* --------------------------------------------------------------------- */
/* Pixel primitives (coordinates in 640x400 screen space) */

static inline void px_set(int sx, int sy, int col)
{
	int lx = sx - RACK_X0;
	int ly = sy - RACK_Y0;
	if (lx < 0 || ly < 0 || lx >= RACK_W || ly >= RACK_H)
		return;
	vgamem_ovl_drawpixel(&rack_ovl, lx, ly, col);
}

static void px_hline(int sx, int sy, int len, int col)
{
	for (int i = 0; i < len; i++)
		px_set(sx + i, sy, col);
}

static void px_vline(int sx, int sy, int len, int col)
{
	for (int i = 0; i < len; i++)
		px_set(sx, sy + i, col);
}

static void px_rect(int sx, int sy, int w, int h, int col)
{
	for (int y = 0; y < h; y++)
		px_hline(sx, sy + y, w, col);
}

static void px_box(int sx, int sy, int w, int h, int col)
{
	if (w < 1 || h < 1)
		return;
	px_hline(sx, sy, w, col);
	px_hline(sx, sy + h - 1, w, col);
	px_vline(sx, sy, h, col);
	px_vline(sx + w - 1, sy, h, col);
}

static void px_bevel_inset(int sx, int sy, int w, int h, int hi, int lo)
{
	if (w < 2 || h < 2)
		return;
	px_hline(sx, sy, w - 1, lo);
	px_vline(sx, sy, h - 1, lo);
	px_hline(sx, sy + h - 1, w, hi);
	px_vline(sx + w - 1, sy, h, hi);
}

static void px_bevel_outset(int sx, int sy, int w, int h, int hi, int lo)
{
	if (w < 2 || h < 2)
		return;
	px_hline(sx, sy, w - 1, hi);
	px_vline(sx, sy, h - 1, hi);
	px_hline(sx, sy + h - 1, w, lo);
	px_vline(sx + w - 1, sy, h, lo);
}

static void px_line(int x0, int y0, int x1, int y1, int col)
{
	int dx = abs(x1 - x0);
	int dy = abs(y1 - y0);
	int sx = (x0 < x1) ? 1 : -1;
	int sy = (y0 < y1) ? 1 : -1;
	int err = dx - dy;

	for (;;) {
		px_set(x0, y0, col);
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = err * 2;
		if (e2 > -dy) {
			err -= dy;
			x0 += sx;
		}
		if (e2 < dx) {
			err += dx;
			y0 += sy;
		}
	}
}

/* --------------------------------------------------------------------- */
/* Embedded 4x5 micro-font (3..4px wide, 5px tall) */

typedef struct {
	uint8_t width;
	uint8_t rows[5]; /* bit (width-1) = leftmost pixel */
} glyph4x5_t;

static glyph4x5_t get_glyph_4x5(char ch)
{
	if (ch >= 'a' && ch <= 'z')
		ch = (char)(ch - 'a' + 'A');

	switch (ch) {
	case 'A': return (glyph4x5_t){4, {0x6, 0x9, 0xF, 0x9, 0x9}};
	case 'B': return (glyph4x5_t){4, {0xE, 0x9, 0xE, 0x9, 0xE}};
	case 'C': return (glyph4x5_t){4, {0x7, 0x8, 0x8, 0x8, 0x7}};
	case 'D': return (glyph4x5_t){4, {0xE, 0x9, 0x9, 0x9, 0xE}};
	case 'E': return (glyph4x5_t){4, {0xF, 0x8, 0xE, 0x8, 0xF}};
	case 'F': return (glyph4x5_t){4, {0xF, 0x8, 0xE, 0x8, 0x8}};
	case 'G': return (glyph4x5_t){4, {0x7, 0x8, 0xB, 0x9, 0x7}};
	case 'H': return (glyph4x5_t){4, {0x9, 0x9, 0xF, 0x9, 0x9}};
	case 'I': return (glyph4x5_t){3, {0x7, 0x2, 0x2, 0x2, 0x7}};
	case 'J': return (glyph4x5_t){4, {0x1, 0x1, 0x1, 0x9, 0x6}};
	case 'K': return (glyph4x5_t){4, {0x9, 0xA, 0xC, 0xA, 0x9}};
	case 'L': return (glyph4x5_t){4, {0x8, 0x8, 0x8, 0x8, 0xF}};
	case 'M': return (glyph4x5_t){4, {0x9, 0xF, 0x9, 0x9, 0x9}};
	case 'N': return (glyph4x5_t){4, {0x9, 0xD, 0xB, 0x9, 0x9}};
	case 'O': return (glyph4x5_t){4, {0x6, 0x9, 0x9, 0x9, 0x6}};
	case 'P': return (glyph4x5_t){4, {0xE, 0x9, 0xE, 0x8, 0x8}};
	case 'Q': return (glyph4x5_t){4, {0x6, 0x9, 0x9, 0xA, 0x5}};
	case 'R': return (glyph4x5_t){4, {0xE, 0x9, 0xE, 0xA, 0x9}};
	case 'S': return (glyph4x5_t){4, {0x7, 0x8, 0x6, 0x1, 0xE}};
	case 'T': return (glyph4x5_t){3, {0x7, 0x2, 0x2, 0x2, 0x2}};
	case 'U': return (glyph4x5_t){4, {0x9, 0x9, 0x9, 0x9, 0x6}};
	case 'V': return (glyph4x5_t){3, {0x5, 0x5, 0x5, 0x5, 0x2}};
	case 'W': return (glyph4x5_t){4, {0x9, 0x9, 0x9, 0xF, 0x9}};
	case 'X': return (glyph4x5_t){4, {0x9, 0x9, 0x6, 0x9, 0x9}};
	case 'Y': return (glyph4x5_t){3, {0x5, 0x5, 0x2, 0x2, 0x2}};
	case 'Z': return (glyph4x5_t){4, {0xF, 0x2, 0x4, 0x8, 0xF}};
	case '0': return (glyph4x5_t){4, {0x6, 0xB, 0x9, 0xD, 0x6}};
	case '1': return (glyph4x5_t){3, {0x2, 0x6, 0x2, 0x2, 0x7}};
	case '2': return (glyph4x5_t){4, {0xE, 0x1, 0x6, 0x8, 0xF}};
	case '3': return (glyph4x5_t){4, {0xE, 0x1, 0x6, 0x1, 0xE}};
	case '4': return (glyph4x5_t){4, {0x9, 0x9, 0xF, 0x1, 0x1}};
	case '5': return (glyph4x5_t){4, {0xF, 0x8, 0xE, 0x1, 0xE}};
	case '6': return (glyph4x5_t){4, {0x7, 0x8, 0xE, 0x9, 0x6}};
	case '7': return (glyph4x5_t){4, {0xF, 0x1, 0x2, 0x4, 0x4}};
	case '8': return (glyph4x5_t){4, {0x6, 0x9, 0x6, 0x9, 0x6}};
	case '9': return (glyph4x5_t){4, {0x6, 0x9, 0x7, 0x1, 0xE}};
	case '/': return (glyph4x5_t){3, {0x1, 0x1, 0x2, 0x4, 0x4}};
	case '-': return (glyph4x5_t){3, {0x0, 0x0, 0x7, 0x0, 0x0}};
	case '+': return (glyph4x5_t){3, {0x0, 0x2, 0x7, 0x2, 0x0}};
	case ':': return (glyph4x5_t){2, {0x0, 0x1, 0x0, 0x1, 0x0}};
	case '.': return (glyph4x5_t){2, {0x0, 0x0, 0x0, 0x0, 0x1}};
	case '%': return (glyph4x5_t){4, {0x9, 0x2, 0x4, 0x9, 0x0}};
	case ' ': return (glyph4x5_t){3, {0x0, 0x0, 0x0, 0x0, 0x0}};
	default:  return (glyph4x5_t){3, {0x0, 0x0, 0x0, 0x0, 0x0}};
	}
}

static int measure_4x5(const char *s)
{
	int w = 0;
	if (!s || !*s)
		return 0;
	for (int i = 0; s[i]; i++) {
		glyph4x5_t g = get_glyph_4x5(s[i]);
		if (i > 0)
			w += 1;
		w += g.width;
	}
	return w;
}

static void draw_text_4x5(const char *s, int sx, int sy, int col)
{
	int cx = sx;
	if (!s)
		return;
	for (int i = 0; s[i]; i++) {
		glyph4x5_t g = get_glyph_4x5(s[i]);
		for (int r = 0; r < 5; r++) {
			uint8_t bits = g.rows[r];
			for (int c = 0; c < g.width; c++) {
				if (bits & (1u << (g.width - 1 - c)))
					px_set(cx + c, sy + r, col);
			}
		}
		cx += g.width + 1;
	}
}

/* --------------------------------------------------------------------- */
/* Embedded 5x7 bitmap font (5px wide, 7px tall, 6px advance) */

typedef struct {
	uint8_t rows[7]; /* bit 4 = leftmost pixel */
} glyph5x7_t;

static glyph5x7_t get_glyph_5x7(char ch)
{
	switch (ch) {
	case 'A': return (glyph5x7_t){{0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}};
	case 'B': return (glyph5x7_t){{0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}};
	case 'C': return (glyph5x7_t){{0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}};
	case 'D': return (glyph5x7_t){{0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}};
	case 'E': return (glyph5x7_t){{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}};
	case 'F': return (glyph5x7_t){{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}};
	case 'G': return (glyph5x7_t){{0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}};
	case 'H': return (glyph5x7_t){{0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}};
	case 'I': return (glyph5x7_t){{0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}};
	case 'J': return (glyph5x7_t){{0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}};
	case 'K': return (glyph5x7_t){{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}};
	case 'L': return (glyph5x7_t){{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}};
	case 'M': return (glyph5x7_t){{0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}};
	case 'N': return (glyph5x7_t){{0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}};
	case 'O': return (glyph5x7_t){{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}};
	case 'P': return (glyph5x7_t){{0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}};
	case 'Q': return (glyph5x7_t){{0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}};
	case 'R': return (glyph5x7_t){{0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}};
	case 'S': return (glyph5x7_t){{0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}};
	case 'T': return (glyph5x7_t){{0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}};
	case 'U': return (glyph5x7_t){{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}};
	case 'V': return (glyph5x7_t){{0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}};
	case 'W': return (glyph5x7_t){{0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}};
	case 'X': return (glyph5x7_t){{0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}};
	case 'Y': return (glyph5x7_t){{0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}};
	case 'Z': return (glyph5x7_t){{0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}};

	case 'a': return (glyph5x7_t){{0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}};
	case 'b': return (glyph5x7_t){{0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x1E}};
	case 'c': return (glyph5x7_t){{0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}};
	case 'd': return (glyph5x7_t){{0x01, 0x01, 0x0F, 0x11, 0x11, 0x11, 0x0F}};
	case 'e': return (glyph5x7_t){{0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}};
	case 'f': return (glyph5x7_t){{0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}};
	case 'g': return (glyph5x7_t){{0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}};
	case 'h': return (glyph5x7_t){{0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}};
	case 'i': return (glyph5x7_t){{0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}};
	case 'j': return (glyph5x7_t){{0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}};
	case 'k': return (glyph5x7_t){{0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}};
	case 'l': return (glyph5x7_t){{0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}};
	case 'm': return (glyph5x7_t){{0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}};
	case 'n': return (glyph5x7_t){{0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}};
	case 'o': return (glyph5x7_t){{0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}};
	case 'p': return (glyph5x7_t){{0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}};
	case 'q': return (glyph5x7_t){{0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x01}};
	case 'r': return (glyph5x7_t){{0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}};
	case 's': return (glyph5x7_t){{0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}};
	case 't': return (glyph5x7_t){{0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}};
	case 'u': return (glyph5x7_t){{0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}};
	case 'v': return (glyph5x7_t){{0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}};
	case 'w': return (glyph5x7_t){{0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}};
	case 'x': return (glyph5x7_t){{0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}};
	case 'y': return (glyph5x7_t){{0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}};
	case 'z': return (glyph5x7_t){{0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}};

	case '0': return (glyph5x7_t){{0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}};
	case '1': return (glyph5x7_t){{0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}};
	case '2': return (glyph5x7_t){{0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}};
	case '3': return (glyph5x7_t){{0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}};
	case '4': return (glyph5x7_t){{0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}};
	case '5': return (glyph5x7_t){{0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}};
	case '6': return (glyph5x7_t){{0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}};
	case '7': return (glyph5x7_t){{0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}};
	case '8': return (glyph5x7_t){{0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}};
	case '9': return (glyph5x7_t){{0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}};

	case ':': return (glyph5x7_t){{0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}};
	case '.': return (glyph5x7_t){{0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}};
	case ',': return (glyph5x7_t){{0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08}};
	case '-': return (glyph5x7_t){{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}};
	case '+': return (glyph5x7_t){{0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}};
	case '/': return (glyph5x7_t){{0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}};
	case '%': return (glyph5x7_t){{0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}};
	case '&': return (glyph5x7_t){{0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}};
	case '(': return (glyph5x7_t){{0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}};
	case ')': return (glyph5x7_t){{0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}};
	case ' ': return (glyph5x7_t){{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
	default:  return (glyph5x7_t){{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
	}
}

static int measure_5x7(const char *s)
{
	int len;
	if (!s || !*s)
		return 0;
	len = (int)strlen(s);
	return len * 6 - 1;
}

static void draw_text_5x7(const char *s, int sx, int sy, int col)
{
	int cx = sx;
	if (!s)
		return;
	for (int i = 0; s[i]; i++) {
		glyph5x7_t g = get_glyph_5x7(s[i]);
		for (int r = 0; r < 7; r++) {
			uint8_t bits = g.rows[r];
			for (int c = 0; c < 5; c++) {
				if (bits & (1u << (4 - c)))
					px_set(cx + c, sy + r, col);
			}
		}
		cx += 6;
	}
}

static void draw_text_5x7_bold(const char *s, int sx, int sy, int col)
{
	draw_text_5x7(s, sx, sy, col);
	draw_text_5x7(s, sx + 1, sy, col);
}

/* --------------------------------------------------------------------- */
/* Widget primitives */

static void draw_rotary_knob(int sx, int sy, int size, double norm,
	int bypassed, int hovered, int active)
{
	double cx = (size - 1) * 0.5;
	double cy = (size - 1) * 0.5;
	double radius = size * 0.5 - 0.5;
	int rim_col = (hovered || active)
		? STEROID_COL_KNOB_HOVER
		: (bypassed ? STEROID_COL_BEVEL_INNER : STEROID_COL_KNOB_RIM);
	int face_col = bypassed ? STEROID_COL_BYPASS_BG : STEROID_COL_KNOB_FACE;
	int hi_col   = bypassed ? STEROID_COL_BYPASS_TXT : STEROID_COL_KNOB_HI;
	int lo_col   = bypassed ? STEROID_COL_BYPASS_BG  : STEROID_COL_KNOB_LO;
	int needle_col = bypassed ? STEROID_COL_BYPASS_TXT : STEROID_COL_KNOB_NEEDLE;

	for (int py = 0; py < size; py++) {
		for (int px = 0; px < size; px++) {
			double dx = px - cx;
			double dy = py - cy;
			double dist = sqrt(dx * dx + dy * dy);
			int col;
			if (dist > radius + 0.35)
				continue;
			if (dist > radius - 0.85) {
				col = rim_col;
			} else if (dist > radius - 2.15) {
				double light = -(dx + dy);
				if (light > 0.55)
					col = hi_col;
				else if (light < -0.55)
					col = lo_col;
				else
					col = face_col;
			} else {
				col = face_col;
			}
			px_set(sx + px, sy + py, col);
		}
	}

	if (norm < 0.0) norm = 0.0;
	if (norm > 1.0) norm = 1.0;

	double angle_deg = 135.0 + norm * 270.0;
	double rad = angle_deg * M_PI / 180.0;
	double r_start = (size >= 18) ? 1.5 : 1.0;
	double r_end = radius - 2.2;
	int x0 = sx + (int)lround(cx + cos(rad) * r_start);
	int y0 = sy + (int)lround(cy + sin(rad) * r_start);
	int x1 = sx + (int)lround(cx + cos(rad) * r_end);
	int y1 = sy + (int)lround(cy + sin(rad) * r_end);

	px_line(x0, y0, x1, y1, needle_col);
	px_set(sx + (int)floor(cx), sy + (int)floor(cy), needle_col);
}

static void draw_bypass_label(int sx, int sy, int w, int h, const char *label,
	int bypassed, int hovered, int is_small_pad)
{
	int bg = bypassed ? STEROID_COL_BYPASS_BG
		: (hovered ? STEROID_COL_BTN_HOVER : STEROID_COL_PANEL_BG);
	int fg = bypassed ? STEROID_COL_BYPASS_TXT : STEROID_COL_INK_DARK;
	int tw = measure_5x7(label);
	int tx = sx + (w - tw) / 2;
	int ty = sy + (h - 7) / 2;

	px_rect(sx, sy, w, h, bg);
	if (bypassed) {
		px_bevel_inset(sx, sy, w, h, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	} else if (hovered) {
		px_bevel_outset(sx, sy, w, h, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	}
	if (is_small_pad && !bypassed) {
		px_rect(sx, sy, w, h, hovered ? STEROID_COL_BTN_HOVER : STEROID_COL_PANEL_BG);
	}
	draw_text_5x7(label, tx, ty, fg);
}

static void draw_lcd_box(int sx, int sy, int w, int h, const char *text,
	int text_col, int focused, int hovered, int show_cursor)
{
	int bg = focused ? STEROID_COL_LCD_FOCUS : STEROID_COL_LCD_BG;
	int tw = measure_5x7(text);
	int tx = sx + w - 3 - tw - (show_cursor ? 3 : 0);
	int ty = sy + (h - 7) / 2;

	if (tx < sx + 2)
		tx = sx + 2;

	px_rect(sx, sy, w, h, bg);
	px_bevel_inset(sx, sy, w, h,
		hovered ? STEROID_COL_KNOB_HOVER : STEROID_COL_BEVEL_HI,
		focused ? STEROID_COL_TIP_BORDER : STEROID_COL_BEVEL_LO);
	draw_text_5x7(text, tx, ty, text_col);
	if (show_cursor) {
		int cx = tx + tw + 1;
		if (cx < sx + w - 2)
			px_vline(cx, sy + 2, h - 4, STEROID_COL_VAL_GREEN);
	}
}

static void draw_spinner_pair(int sx, int sy, int w, int h_half,
	int hover_up, int hover_dn, int active_up, int active_dn, int bypassed)
{
	/* Up button */
	int bg_up = active_up ? STEROID_COL_BTN_ACTIVE
		: (hover_up ? STEROID_COL_BTN_HOVER : STEROID_COL_BTN_BG);
	int bg_dn = active_dn ? STEROID_COL_BTN_ACTIVE
		: (hover_dn ? STEROID_COL_BTN_HOVER : STEROID_COL_BTN_BG);
	int fg = bypassed ? STEROID_COL_BYPASS_TXT : STEROID_COL_INK_DARK;
	int mx = sx + w / 2;

	px_rect(sx, sy, w, h_half, bg_up);
	if (active_up)
		px_bevel_inset(sx, sy, w, h_half, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	else
		px_bevel_outset(sx, sy, w, h_half, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	/* Up arrow triangle */
	px_set(mx, sy + 1, fg);
	px_hline(mx - 1, sy + 2, 3, fg);
	px_hline(mx - 2, sy + 3, 5, fg);

	/* Down button */
	int sy2 = sy + h_half;
	px_rect(sx, sy2, w, h_half, bg_dn);
	if (active_dn)
		px_bevel_inset(sx, sy2, w, h_half, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	else
		px_bevel_outset(sx, sy2, w, h_half, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	/* Down arrow triangle */
	px_hline(mx - 2, sy2 + 2, 5, fg);
	px_hline(mx - 1, sy2 + 3, 3, fg);
	px_set(mx, sy2 + 4, fg);
}

static void draw_checkbox_8x8(int sx, int sy, int checked, int hovered, int bypassed)
{
	int bg = hovered ? STEROID_COL_BTN_HOVER : STEROID_COL_PANEL_BG;
	px_rect(sx, sy, 8, 8, bg);
	px_bevel_inset(sx, sy, 8, 8,
		hovered ? STEROID_COL_KNOB_HOVER : STEROID_COL_BEVEL_HI,
		STEROID_COL_BEVEL_LO);
	if (checked) {
		int col = bypassed ? STEROID_COL_BYPASS_TXT : STEROID_COL_INK_DARK;
		px_line(sx + 2, sy + 4, sx + 3, sy + 5, col);
		px_line(sx + 3, sy + 5, sx + 5, sy + 2, col);
		px_set(sx + 3, sy + 4, col);
	}
}

static void draw_hslider(int sx, int sy, int w, int h, double norm,
	int enabled, int hovered, int active)
{
	if (norm < 0.0) norm = 0.0;
	if (norm > 1.0) norm = 1.0;

	px_rect(sx, sy, w, h, STEROID_COL_SLIDER_BG);
	px_bevel_inset(sx, sy, w, h,
		(hovered || active) ? STEROID_COL_KNOB_HOVER : STEROID_COL_BEVEL_HI,
		STEROID_COL_BEVEL_LO);

	int thumb_w = 5;
	int thumb_h = h - 6;
	int inner_x = sx + 3;
	int travel = (w - 6) - thumb_w;
	if (travel < 0) travel = 0;
	int tx = inner_x + (int)lround(norm * travel);
	int ty = sy + 3;
	int tcol = enabled
		? ((hovered || active) ? STEROID_COL_KNOB_NEEDLE : STEROID_COL_SLIDER_THUMB)
		: STEROID_COL_INK_MUTED;

	px_rect(tx, ty, thumb_w, thumb_h, tcol);
}

static void draw_vw_button(int sx, int sy, int w, int h, int wave_idx,
	int selected, int hovered)
{
	int bg = selected ? STEROID_COL_BTN_ACTIVE
		: (hovered ? STEROID_COL_BTN_HOVER : STEROID_COL_BTN_BG);
	int fg = STEROID_COL_INK_DARK;

	px_rect(sx, sy, w, h, bg);
	if (selected) {
		px_bevel_inset(sx, sy, w, h, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	} else {
		px_bevel_outset(sx, sy, w, h, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	}

	switch (wave_idx) {
	case 0: { /* Sine wave ~ */
		static const uint8_t sine_y[12] = {3, 2, 1, 1, 2, 3, 4, 5, 5, 4, 3, 2};
		int ox = sx + 5;
		int oy = sy + 4;
		for (int i = 0; i < 11; i++)
			px_line(ox + i, oy + sine_y[i], ox + i + 1, oy + sine_y[i + 1], fg);
		break;
	}
	case 1: { /* Ramp/Triangle /\ */
		int ox = sx + 5;
		int oy = sy + 4;
		px_line(ox, oy + 5, ox + 5, oy, fg);
		px_line(ox + 6, oy, ox + 11, oy + 5, fg);
		break;
	}
	case 2: { /* Square |_| */
		int ox = sx + 5;
		int oy = sy + 4;
		px_vline(ox + 1, oy, 6, fg);
		px_hline(ox + 1, oy + 5, 5, fg);
		px_vline(ox + 6, oy, 6, fg);
		px_hline(ox + 6, oy, 5, fg);
		px_vline(ox + 10, oy, 6, fg);
		break;
	}
	default: /* Rnd */
		draw_text_5x7("Rnd", sx + (w - measure_5x7("Rnd")) / 2, sy + (h - 7) / 2 + 1, fg);
		break;
	}
}

/* --------------------------------------------------------------------- */
/* Readout formatting (shared with tooltips and status bar flash) */

void steroid_ui_format_readout(int ctrl_id, const struct song_sample *smp, char *buf, size_t bufsz)
{
	const steroid_sample_fx_t *fx;
	steroid_sample_fx_t fallback;

	if (!buf || bufsz == 0)
		return;

	if (smp) {
		fx = &smp->steroid_fx;
	} else {
		steroid_fx_init_defaults(&fallback);
		fx = &fallback;
	}

	switch (ctrl_id) {
	case STEROID_CTRL_EQ_LOW:
		snprintf(buf, bufsz, "EQ LOW: %+.1fdB", (double)fx->eq_low_db);
		break;
	case STEROID_CTRL_EQ_MID:
		snprintf(buf, bufsz, "EQ MID: %+.1fdB", (double)fx->eq_mid_db);
		break;
	case STEROID_CTRL_EQ_HI:
		snprintf(buf, bufsz, "EQ HI: %+.1fdB", (double)fx->eq_hi_db);
		break;

	case STEROID_CTRL_DB_COMP:
		snprintf(buf, bufsz, "DB COMP: %.0f%%", (double)fx->db_comp);
		break;
	case STEROID_CTRL_DB_FMS: {
		const char *mode = (fx->db_fms_mode == STEROID_DB_FAST) ? "FAST"
			: (fx->db_fms_mode == STEROID_DB_SLOW) ? "SLOW" : "AUTO";
		snprintf(buf, bufsz, "DB F/M/S: %s", mode);
		break;
	}
	case STEROID_CTRL_DB_MAKE:
		snprintf(buf, bufsz, "DB MAKE: %+.1fdB", (double)fx->db_make_db);
		break;

	case STEROID_CTRL_ECHO_MX:
		snprintf(buf, bufsz, "ECHO MX: %.0f%%", (double)fx->echo_mix);
		break;
	case STEROID_CTRL_ECHO_DEL:
		snprintf(buf, bufsz, "ECHO DEL: %.0fms", (double)fx->echo_delay_ms);
		break;
	case STEROID_CTRL_ECHO_FBK:
		snprintf(buf, bufsz, "ECHO FBK: %.0f%%", (double)fx->echo_fbk);
		break;
	case STEROID_CTRL_ECHO_SPR:
		snprintf(buf, bufsz, "ECHO SPR: %.0f%%", (double)fx->echo_spread);
		break;
	case STEROID_CTRL_ECHO_DRV:
		snprintf(buf, bufsz, "ECHO DRV: %.0f%%", (double)fx->echo_drive);
		break;
	case STEROID_CTRL_ECHO_MOD:
		snprintf(buf, bufsz, "ECHO MOD: %.0f%%", (double)fx->echo_mod);
		break;
	case STEROID_CTRL_ECHO_DIF:
		snprintf(buf, bufsz, "ECHO DIF: %.0f%%", (double)fx->echo_diff);
		break;
	case STEROID_CTRL_ECHO_EQ:
		snprintf(buf, bufsz, "ECHO EQ: %.0f%%", (double)fx->echo_eq);
		break;

	case STEROID_CTRL_REV_MX:
		snprintf(buf, bufsz, "REV MX: %.0f%%", (double)fx->rev_mix);
		break;
	case STEROID_CTRL_REV_PRD:
		snprintf(buf, bufsz, "REV PRD: %.0fms", (double)fx->rev_predelay_ms);
		break;
	case STEROID_CTRL_REV_DEC:
		snprintf(buf, bufsz, "REV DEC: %.2fs", (double)fx->rev_decay_sec);
		break;
	case STEROID_CTRL_REV_DMP:
		snprintf(buf, bufsz, "REV DMP: %.0f%%", (double)fx->rev_damp);
		break;
	case STEROID_CTRL_REV_SHP:
		snprintf(buf, bufsz, "REV SHP: %.0f%%", (double)fx->rev_shape);
		break;
	case STEROID_CTRL_REV_DIF:
		snprintf(buf, bufsz, "REV DIF: %.0f%%", (double)fx->rev_diff);
		break;
	case STEROID_CTRL_REV_MOD:
		snprintf(buf, bufsz, "REV MOD: %.0f%%", (double)fx->rev_mod);
		break;
	case STEROID_CTRL_REV_EQ:
		snprintf(buf, bufsz, "REV EQ: %.0f%%", (double)fx->rev_eq);
		break;

	case STEROID_CTRL_BYPASS_EQ:
		snprintf(buf, bufsz, "EQ: %s", (fx->bypass_flags & STEROID_BYPASS_EQ) ? "BYPASSED" : "ACTIVE");
		break;
	case STEROID_CTRL_BYPASS_DB:
		snprintf(buf, bufsz, "DB: %s", (fx->bypass_flags & STEROID_BYPASS_DB) ? "BYPASSED" : "ACTIVE");
		break;
	case STEROID_CTRL_BYPASS_PITCH:
		snprintf(buf, bufsz, "PITCH: %s", (fx->bypass_flags & STEROID_BYPASS_PITCH) ? "BYPASSED" : "ACTIVE");
		break;
	case STEROID_CTRL_BYPASS_ECHO:
		snprintf(buf, bufsz, "ECHO: %s", (fx->bypass_flags & STEROID_BYPASS_ECHO) ? "BYPASSED" : "ACTIVE");
		break;
	case STEROID_CTRL_BYPASS_REV:
		snprintf(buf, bufsz, "REV: %s", (fx->bypass_flags & STEROID_BYPASS_REV) ? "BYPASSED" : "ACTIVE");
		break;

	case STEROID_CTRL_TAP_A:
		snprintf(buf, bufsz, "ECHO TAP A: %s", (fx->echo_taps & STEROID_TAP_A) ? "ON" : "OFF");
		break;
	case STEROID_CTRL_TAP_B:
		snprintf(buf, bufsz, "ECHO TAP B: %s", (fx->echo_taps & STEROID_TAP_B) ? "ON" : "OFF");
		break;
	case STEROID_CTRL_TAP_C:
		snprintf(buf, bufsz, "ECHO TAP C: %s", (fx->echo_taps & STEROID_TAP_C) ? "ON" : "OFF");
		break;
	case STEROID_CTRL_TAP_D:
		snprintf(buf, bufsz, "ECHO TAP D: %s", (fx->echo_taps & STEROID_TAP_D) ? "ON" : "OFF");
		break;

	case STEROID_CTRL_PITCH_TO_BOX:
	case STEROID_CTRL_PITCH_TO_UP:
	case STEROID_CTRL_PITCH_TO_DN: {
		double orig = smp ? steroid_sample_orig_duration_sec(smp) : 0.0;
		double disp = (fx->pitch_target_sec > 0.0f) ? (double)fx->pitch_target_sec : orig;
		snprintf(buf, bufsz, "PITCH TO: %.4fs", disp);
		break;
	}
	case STEROID_CTRL_PITCH_CENTS_BOX:
	case STEROID_CTRL_PITCH_CENTS_UP:
	case STEROID_CTRL_PITCH_CENTS_DN:
		snprintf(buf, bufsz, "PITCH CENTS: %+d", (int)fx->pitch_cents);
		break;
	case STEROID_CTRL_PITCH_SEMI_BOX:
	case STEROID_CTRL_PITCH_SEMI_UP:
	case STEROID_CTRL_PITCH_SEMI_DN:
		snprintf(buf, bufsz, "PITCH SEMI: %+d", (int)fx->pitch_semitones);
		break;
	case STEROID_CTRL_PITCH_FORMANT:
		snprintf(buf, bufsz, "KEEP FORMANT: %s", fx->pitch_keep_formant ? "ON" : "OFF");
		break;
	case STEROID_CTRL_PITCH_WRAP:
		snprintf(buf, bufsz, "WRAP LOOP: %s", fx->pitch_wrap_loop ? "ON" : "OFF");
		break;

	case STEROID_CTRL_OLD_DV:
		snprintf(buf, bufsz, "DEFAULT VOL: %u", smp ? (unsigned)(smp->volume / 4) : 64u);
		break;
	case STEROID_CTRL_OLD_GV:
		snprintf(buf, bufsz, "GLOBAL VOL: %u", smp ? (unsigned)smp->global_volume : 64u);
		break;
	case STEROID_CTRL_OLD_DP:
	case STEROID_CTRL_OLD_DP_LABEL:
		if (smp && !(smp->flags & CHN_PANNING))
			snprintf(buf, bufsz, "DEFAULT PAN: Off");
		else
			snprintf(buf, bufsz, "DEFAULT PAN: %u", smp ? (unsigned)smp->panning : 128u);
		break;
	case STEROID_CTRL_OLD_VW_SINE:
		snprintf(buf, bufsz, "VIB WAVE: SINE");
		break;
	case STEROID_CTRL_OLD_VW_RAMP:
		snprintf(buf, bufsz, "VIB WAVE: RAMP");
		break;
	case STEROID_CTRL_OLD_VW_SQUARE:
		snprintf(buf, bufsz, "VIB WAVE: SQUARE");
		break;
	case STEROID_CTRL_OLD_VW_RND:
		snprintf(buf, bufsz, "VIB WAVE: RANDOM");
		break;
	case STEROID_CTRL_OLD_VS:
		snprintf(buf, bufsz, "VIB SPEED: %u", smp ? (unsigned)smp->vib_speed : 0u);
		break;
	case STEROID_CTRL_OLD_VD:
		snprintf(buf, bufsz, "VIB DEPTH: %u", smp ? (unsigned)smp->vib_depth : 0u);
		break;
	case STEROID_CTRL_OLD_VR:
		snprintf(buf, bufsz, "VIB RATE: %u", smp ? (unsigned)smp->vib_rate : 0u);
		break;
	default:
		buf[0] = '\0';
		break;
	}
}

/* --------------------------------------------------------------------- */
/* Panel renderers */

static void draw_panel_eq_db(steroid_ui_state_t *st, const steroid_sample_fx_t *fx)
{
	const int x = 288, y = 200, w = 120;
	const int knob_x[3] = { 313, 344, 375 };
	int eq_byp = !!(fx->bypass_flags & STEROID_BYPASS_EQ);
	int db_byp = !!(fx->bypass_flags & STEROID_BYPASS_DB);

	/* Row 1: EQ (y = 200..231) */
	px_bevel_inset(x, y, w, 32, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	st->rects[STEROID_CTRL_BYPASS_EQ] = (steroid_rect_t){ 290, 208, 19, 13 };
	draw_bypass_label(290, 208, 19, 13, "EQ", eq_byp,
		st->hover_ctrl == STEROID_CTRL_BYPASS_EQ, 1);

	{
		static const char *const labels[3] = { "LOW", "MID", "HI" };
		static const int ids[3] = {
			STEROID_CTRL_EQ_LOW, STEROID_CTRL_EQ_MID, STEROID_CTRL_EQ_HI
		};
		double norms[3] = {
			(fx->eq_low_db + 12.0) / 24.0,
			(fx->eq_mid_db + 12.0) / 24.0,
			(fx->eq_hi_db  + 12.0) / 24.0,
		};
		for (int i = 0; i < 3; i++) {
			int id = ids[i];
			int lw = measure_4x5(labels[i]);
			st->rects[id] = (steroid_rect_t){ knob_x[i], 204, 20, 20 };
			draw_rotary_knob(knob_x[i], 204, 20, norms[i], eq_byp,
				st->hover_ctrl == id, st->active_ctrl == id);
			draw_text_4x5(labels[i], knob_x[i] + (20 - lw) / 2, 226,
				eq_byp ? STEROID_COL_INK_MUTED : STEROID_COL_INK_DARK);
		}
	}

	/* Row 2: DB (y = 232..263) */
	px_bevel_inset(x, 232, w, 32, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	st->rects[STEROID_CTRL_BYPASS_DB] = (steroid_rect_t){ 290, 238, 19, 13 };
	draw_bypass_label(290, 238, 19, 13, "DB", db_byp,
		st->hover_ctrl == STEROID_CTRL_BYPASS_DB, 1);

	{
		static const char *const labels[3] = { "COMP", "F/M/S", "MAKE" };
		static const int ids[3] = {
			STEROID_CTRL_DB_COMP, STEROID_CTRL_DB_FMS, STEROID_CTRL_DB_MAKE
		};
		double fms_norm = (fx->db_fms_mode == STEROID_DB_FAST) ? 0.0
			: (fx->db_fms_mode == STEROID_DB_SLOW) ? 1.0 : 0.5;
		double norms[3] = {
			fx->db_comp / 100.0,
			fms_norm,
			(fx->db_make_db + 12.0) / 36.0,
		};
		for (int i = 0; i < 3; i++) {
			int id = ids[i];
			int lw = measure_4x5(labels[i]);
			st->rects[id] = (steroid_rect_t){ knob_x[i], 234, 20, 20 };
			draw_rotary_knob(knob_x[i], 234, 20, norms[i], db_byp,
				st->hover_ctrl == id, st->active_ctrl == id);
			draw_text_4x5(labels[i], knob_x[i] + (20 - lw) / 2, 256,
				db_byp ? STEROID_COL_INK_MUTED : STEROID_COL_INK_DARK);
		}

		/* 3 discrete detent dots around F/M/S knob (7 o'clock, 12 o'clock, 5 o'clock) */
		static const int det_dx[3] = { -9, 0, 10 };
		static const int det_dy[3] = {  8, -10, 8 };
		int cx = knob_x[1] + 9;
		int cy = 234 + 9;
		for (int d = 0; d < 3; d++) {
			int active_det = ((int)fx->db_fms_mode == d);
			int dcol = db_byp ? STEROID_COL_BYPASS_TXT
				: (active_det ? STEROID_COL_INK_DARK : STEROID_COL_KNOB_TICK);
			int px = cx + det_dx[d];
			int py = cy + det_dy[d];
			px_set(px, py, dcol);
			if (d == 1)
				px_set(px + 1, py, dcol);
			if (active_det)
				px_set(px, py + (d == 1 ? 0 : 1), dcol);
		}
	}
}

static void draw_panel_pitch_shift(steroid_ui_state_t *st, const song_sample_t *smp,
	const steroid_sample_fx_t *fx)
{
	const int x = 288, y = 266, w = 120, h = 68;
	int byp = !!(fx->bypass_flags & STEROID_BYPASS_PITCH);
	int lbl_col = byp ? STEROID_COL_INK_MUTED : STEROID_COL_INK_DARK;
	char buf[32];

	/* Frame with embedded top title "Pitch Shift" */
	px_bevel_inset(x, y + 3, w, h - 3, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	px_hline(293, y + 3, 71, STEROID_COL_PANEL_BG);

	st->rects[STEROID_CTRL_BYPASS_PITCH] = (steroid_rect_t){ 293, y - 1, 71, 9 };
	draw_bypass_label(293, y - 1, 71, 9, "Pitch Shift", byp,
		st->hover_ctrl == STEROID_CTRL_BYPASS_PITCH, 1);

	/* DURATION section */
	draw_text_4x5("DURATION", 291, 274, lbl_col);
	draw_text_4x5("FROM", 291, 280, lbl_col);
	draw_text_4x5("TO", 344, 280, lbl_col);

	double orig_sec = smp ? steroid_sample_orig_duration_sec(smp) : 0.0;
	double to_sec = (fx->pitch_target_sec > 0.0f) ? (double)fx->pitch_target_sec : orig_sec;

	if (orig_sec >= 10.0)
		snprintf(buf, sizeof(buf), "%.3fs", orig_sec);
	else
		snprintf(buf, sizeof(buf), "%.4fs", orig_sec);
	draw_lcd_box(291, 286, 51, 12, buf,
		byp ? STEROID_COL_BYPASS_TXT : STEROID_COL_VAL_GREEN, 0, 0, 0);

	if (st->edit_field == STEROID_EDIT_TO) {
		snprintf(buf, sizeof(buf), "%s", st->edit_buf);
	} else if (to_sec >= 10.0) {
		snprintf(buf, sizeof(buf), "%.3fs", to_sec);
	} else {
		snprintf(buf, sizeof(buf), "%.4fs", to_sec);
	}
	st->rects[STEROID_CTRL_PITCH_TO_BOX] = (steroid_rect_t){ 344, 286, 51, 12 };
	draw_lcd_box(344, 286, 51, 12, buf,
		byp ? STEROID_COL_BYPASS_TXT : STEROID_COL_VAL_CREAM,
		st->edit_field == STEROID_EDIT_TO,
		st->hover_ctrl == STEROID_CTRL_PITCH_TO_BOX,
		st->edit_field == STEROID_EDIT_TO);

	st->rects[STEROID_CTRL_PITCH_TO_UP] = (steroid_rect_t){ 396, 286, 9, 6 };
	st->rects[STEROID_CTRL_PITCH_TO_DN] = (steroid_rect_t){ 396, 292, 9, 6 };
	draw_spinner_pair(396, 286, 9, 6,
		st->hover_ctrl == STEROID_CTRL_PITCH_TO_UP,
		st->hover_ctrl == STEROID_CTRL_PITCH_TO_DN,
		st->active_ctrl == STEROID_CTRL_PITCH_TO_UP,
		st->active_ctrl == STEROID_CTRL_PITCH_TO_DN, byp);

	/* PITCH CHANGE section */
	draw_text_4x5("PITCH CHANGE", 291, 299, lbl_col);
	draw_text_4x5("CENTS", 291, 305, lbl_col);
	draw_text_4x5("SEMITONES", 350, 305, lbl_col);

	if (st->edit_field == STEROID_EDIT_CENTS)
		snprintf(buf, sizeof(buf), "%s", st->edit_buf);
	else
		snprintf(buf, sizeof(buf), "%d", (int)fx->pitch_cents);
	st->rects[STEROID_CTRL_PITCH_CENTS_BOX] = (steroid_rect_t){ 291, 311, 44, 12 };
	draw_lcd_box(291, 311, 44, 12, buf,
		byp ? STEROID_COL_BYPASS_TXT : STEROID_COL_VAL_CREAM,
		st->edit_field == STEROID_EDIT_CENTS,
		st->hover_ctrl == STEROID_CTRL_PITCH_CENTS_BOX,
		st->edit_field == STEROID_EDIT_CENTS);

	st->rects[STEROID_CTRL_PITCH_CENTS_UP] = (steroid_rect_t){ 336, 311, 9, 6 };
	st->rects[STEROID_CTRL_PITCH_CENTS_DN] = (steroid_rect_t){ 336, 317, 9, 6 };
	draw_spinner_pair(336, 311, 9, 6,
		st->hover_ctrl == STEROID_CTRL_PITCH_CENTS_UP,
		st->hover_ctrl == STEROID_CTRL_PITCH_CENTS_DN,
		st->active_ctrl == STEROID_CTRL_PITCH_CENTS_UP,
		st->active_ctrl == STEROID_CTRL_PITCH_CENTS_DN, byp);

	if (st->edit_field == STEROID_EDIT_SEMI)
		snprintf(buf, sizeof(buf), "%s", st->edit_buf);
	else
		snprintf(buf, sizeof(buf), "%d", (int)fx->pitch_semitones);
	st->rects[STEROID_CTRL_PITCH_SEMI_BOX] = (steroid_rect_t){ 350, 311, 45, 12 };
	draw_lcd_box(350, 311, 45, 12, buf,
		byp ? STEROID_COL_BYPASS_TXT : STEROID_COL_VAL_CREAM,
		st->edit_field == STEROID_EDIT_SEMI,
		st->hover_ctrl == STEROID_CTRL_PITCH_SEMI_BOX,
		st->edit_field == STEROID_EDIT_SEMI);

	st->rects[STEROID_CTRL_PITCH_SEMI_UP] = (steroid_rect_t){ 396, 311, 9, 6 };
	st->rects[STEROID_CTRL_PITCH_SEMI_DN] = (steroid_rect_t){ 396, 317, 9, 6 };
	draw_spinner_pair(396, 311, 9, 6,
		st->hover_ctrl == STEROID_CTRL_PITCH_SEMI_UP,
		st->hover_ctrl == STEROID_CTRL_PITCH_SEMI_DN,
		st->active_ctrl == STEROID_CTRL_PITCH_SEMI_UP,
		st->active_ctrl == STEROID_CTRL_PITCH_SEMI_DN, byp);

	/* Bottom checkboxes */
	draw_text_4x5("KEEP FORMANT", 291, 325, lbl_col);
	st->rects[STEROID_CTRL_PITCH_FORMANT] = (steroid_rect_t){ 352, 324, 8, 8 };
	draw_checkbox_8x8(352, 324, fx->pitch_keep_formant,
		st->hover_ctrl == STEROID_CTRL_PITCH_FORMANT, byp);

	draw_text_4x5("WRAP", 365, 325, lbl_col);
	st->rects[STEROID_CTRL_PITCH_WRAP] = (steroid_rect_t){ 388, 324, 8, 8 };
	draw_checkbox_8x8(388, 324, fx->pitch_wrap_loop,
		st->hover_ctrl == STEROID_CTRL_PITCH_WRAP, byp);
}

static void draw_panel_old_functions(steroid_ui_state_t *st, const song_sample_t *smp)
{
	const int x = 411, y = 200, w = 221, h = 115;
	char buf[16];

	/* Outer double bevel: 2px outset + 4px margin + 1px inset inner frame */
	px_bevel_outset(x, y, w, h, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	px_bevel_outset(x + 1, y + 1, w - 2, h - 2, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);

	px_bevel_inset(x + 6, y + 6, w - 12, h - 12, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	px_hline(x + 18, y + 6, 86, STEROID_COL_PANEL_BG);
	draw_text_5x7_bold("Old Functions", x + 22, y + 3, STEROID_COL_INK_DARK);

	unsigned dv = smp ? MIN(smp->volume / 4u, 64u) : 64u;
	unsigned gv = smp ? MIN(smp->global_volume, 64u) : 64u;
	unsigned dp = smp ? MIN(smp->panning, 256u) : 128u;
	int dp_on = smp ? !!(smp->flags & CHN_PANNING) : 0;
	unsigned vs = smp ? MIN(smp->vib_speed, 64u) : 0u;
	unsigned vd = smp ? MIN(smp->vib_depth, 32u) : 0u;
	unsigned vr = smp ? MIN(smp->vib_rate, 255u) : 0u;
	unsigned vtype = smp ? smp->vib_type : VIB_SINE;

	/* Row 1: DV, GV, DP */
	const int r1y = y + 24;
	draw_text_5x7("DV:", 420, r1y + 4, STEROID_COL_INK_DARK);
	st->rects[STEROID_CTRL_OLD_DV] = (steroid_rect_t){ 438, r1y, 27, 14 };
	draw_hslider(438, r1y, 27, 14, dv / 64.0, 1,
		st->hover_ctrl == STEROID_CTRL_OLD_DV,
		st->active_ctrl == STEROID_CTRL_OLD_DV);
	snprintf(buf, sizeof(buf), "%03u", dv);
	draw_text_5x7(buf, 467, r1y + 4, STEROID_COL_INK_DARK);

	draw_text_5x7("GV:", 488, r1y + 4, STEROID_COL_INK_DARK);
	st->rects[STEROID_CTRL_OLD_GV] = (steroid_rect_t){ 506, r1y, 27, 14 };
	draw_hslider(506, r1y, 27, 14, gv / 64.0, !(smp && (smp->flags & CHN_MUTE)),
		st->hover_ctrl == STEROID_CTRL_OLD_GV,
		st->active_ctrl == STEROID_CTRL_OLD_GV);
	snprintf(buf, sizeof(buf), "%03u", gv);
	draw_text_5x7(buf, 535, r1y + 4,
		(smp && (smp->flags & CHN_MUTE)) ? STEROID_COL_INK_MUTED : STEROID_COL_INK_DARK);

	st->rects[STEROID_CTRL_OLD_DP_LABEL] = (steroid_rect_t){ 555, r1y, 18, 14 };
	draw_text_5x7("DP:", 556, r1y + 4,
		(st->hover_ctrl == STEROID_CTRL_OLD_DP_LABEL) ? STEROID_COL_KNOB_HOVER : STEROID_COL_INK_DARK);
	st->rects[STEROID_CTRL_OLD_DP] = (steroid_rect_t){ 574, r1y, 27, 14 };
	draw_hslider(574, r1y, 27, 14, dp / 256.0, dp_on,
		st->hover_ctrl == STEROID_CTRL_OLD_DP,
		st->active_ctrl == STEROID_CTRL_OLD_DP);
	if (dp_on)
		snprintf(buf, sizeof(buf), "%03u", dp);
	else
		snprintf(buf, sizeof(buf), "Off");
	draw_text_5x7(buf, 603, r1y + 4,
		dp_on ? STEROID_COL_INK_DARK : STEROID_COL_INK_MUTED);

	/* Row 2: VW buttons */
	const int r2y = y + 51;
	draw_text_5x7("VW:", 420, r2y + 4, STEROID_COL_INK_DARK);
	{
		static const int vw_ids[4] = {
			STEROID_CTRL_OLD_VW_SINE,
			STEROID_CTRL_OLD_VW_RAMP,
			STEROID_CTRL_OLD_VW_SQUARE,
			STEROID_CTRL_OLD_VW_RND,
		};
		for (int i = 0; i < 4; i++) {
			int bx = 440 + i * 25;
			int id = vw_ids[i];
			st->rects[id] = (steroid_rect_t){ bx, r2y, 22, 14 };
			draw_vw_button(bx, r2y, 22, 14, i,
				(int)vtype == i, st->hover_ctrl == id);
		}
	}

	/* Row 3: VS, VD, VR */
	const int r3y = y + 78;
	draw_text_5x7("VS:", 420, r3y + 4, STEROID_COL_INK_DARK);
	st->rects[STEROID_CTRL_OLD_VS] = (steroid_rect_t){ 438, r3y, 27, 14 };
	draw_hslider(438, r3y, 27, 14, vs / 64.0, 1,
		st->hover_ctrl == STEROID_CTRL_OLD_VS,
		st->active_ctrl == STEROID_CTRL_OLD_VS);
	snprintf(buf, sizeof(buf), "%03u", vs);
	draw_text_5x7(buf, 467, r3y + 4, STEROID_COL_INK_DARK);

	draw_text_5x7("VD:", 488, r3y + 4, STEROID_COL_INK_DARK);
	st->rects[STEROID_CTRL_OLD_VD] = (steroid_rect_t){ 506, r3y, 27, 14 };
	draw_hslider(506, r3y, 27, 14, vd / 32.0, 1,
		st->hover_ctrl == STEROID_CTRL_OLD_VD,
		st->active_ctrl == STEROID_CTRL_OLD_VD);
	snprintf(buf, sizeof(buf), "%03u", vd);
	draw_text_5x7(buf, 535, r3y + 4, STEROID_COL_INK_DARK);

	draw_text_5x7("VR:", 556, r3y + 4, STEROID_COL_INK_DARK);
	st->rects[STEROID_CTRL_OLD_VR] = (steroid_rect_t){ 574, r3y, 27, 14 };
	draw_hslider(574, r3y, 27, 14, vr / 255.0, 1,
		st->hover_ctrl == STEROID_CTRL_OLD_VR,
		st->active_ctrl == STEROID_CTRL_OLD_VR);
	snprintf(buf, sizeof(buf), "%03u", vr);
	draw_text_5x7(buf, 603, r3y + 4, STEROID_COL_INK_DARK);
}

static void draw_panel_echo_reverb(steroid_ui_state_t *st, const steroid_sample_fx_t *fx)
{
	const int x = 288, y = 336, w = 344, h = 56;
	int echo_byp = !!(fx->bypass_flags & STEROID_BYPASS_ECHO);
	int rev_byp  = !!(fx->bypass_flags & STEROID_BYPASS_REV);

	/* Frame with embedded top title "Echo & Reverb" */
	px_bevel_inset(x, y + 3, w, h - 3, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
	px_hline(295, y + 3, 83, STEROID_COL_PANEL_BG);
	draw_text_5x7("Echo & Reverb", 297, y, STEROID_COL_INK_DARK);

	/* Row 1: ECHO */
	st->rects[STEROID_CTRL_BYPASS_ECHO] = (steroid_rect_t){ 290, 349, 25, 14 };
	draw_bypass_label(290, 349, 25, 14, "ECHO", echo_byp,
		st->hover_ctrl == STEROID_CTRL_BYPASS_ECHO, 1);

	{
		static const char *const labels[8] = {
			"MX", "DEL", "FBK", "SPR", "DRV", "MOD", "DIF", "EQ"
		};
		static const int ids[8] = {
			STEROID_CTRL_ECHO_MX, STEROID_CTRL_ECHO_DEL,
			STEROID_CTRL_ECHO_FBK, STEROID_CTRL_ECHO_SPR,
			STEROID_CTRL_ECHO_DRV, STEROID_CTRL_ECHO_MOD,
			STEROID_CTRL_ECHO_DIF, STEROID_CTRL_ECHO_EQ
		};
		double norms[8] = {
			fx->echo_mix / 100.0,
			(fx->echo_delay_ms - 10.0) / 1490.0,
			fx->echo_fbk / 95.0,
			fx->echo_spread / 100.0,
			fx->echo_drive / 100.0,
			fx->echo_mod / 100.0,
			fx->echo_diff / 100.0,
			fx->echo_eq / 100.0,
		};
		for (int i = 0; i < 8; i++) {
			int kx = 318 + i * 32;
			int ky = 349;
			int id = ids[i];
			st->rects[id] = (steroid_rect_t){ kx, ky, 14, 14 };
			draw_rotary_knob(kx, ky, 14, norms[i], echo_byp,
				st->hover_ctrl == id, st->active_ctrl == id);
			draw_text_4x5(labels[i], kx + 16, ky + 5,
				echo_byp ? STEROID_COL_INK_MUTED : STEROID_COL_INK_DARK);
		}
	}

	/* 4 compact tap buttons A, B, C, D on ECHO row only */
	{
		static const int tap_x[4] = { 574, 587, 600, 613 };
		static const uint8_t tap_mask[4] = {
			STEROID_TAP_A, STEROID_TAP_B, STEROID_TAP_C, STEROID_TAP_D
		};
		static const int tap_ids[4] = {
			STEROID_CTRL_TAP_A, STEROID_CTRL_TAP_B,
			STEROID_CTRL_TAP_C, STEROID_CTRL_TAP_D
		};
		static const char *const tap_lbl[4] = { "A", "B", "C", "D" };
		for (int i = 0; i < 4; i++) {
			int id = tap_ids[i];
			int on = !!(fx->echo_taps & tap_mask[i]);
			int hov = (st->hover_ctrl == id);
			int bg = on ? STEROID_COL_BTN_ACTIVE
				: (hov ? STEROID_COL_BTN_HOVER : STEROID_COL_BTN_BG);
			int fg = echo_byp ? STEROID_COL_BYPASS_TXT
				: (on ? STEROID_COL_INK_DARK : STEROID_COL_INK_MUTED);
			st->rects[id] = (steroid_rect_t){ tap_x[i], 350, 11, 13 };
			px_rect(tap_x[i], 350, 11, 13, bg);
			if (on)
				px_bevel_inset(tap_x[i], 350, 11, 13, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
			else
				px_bevel_outset(tap_x[i], 350, 11, 13, STEROID_COL_BEVEL_HI, STEROID_COL_BEVEL_LO);
			draw_text_5x7(tap_lbl[i], tap_x[i] + 3, 353, fg);
		}
	}

	/* Row 2: REV */
	st->rects[STEROID_CTRL_BYPASS_REV] = (steroid_rect_t){ 290, 369, 25, 14 };
	draw_bypass_label(290, 369, 25, 14, "REV", rev_byp,
		st->hover_ctrl == STEROID_CTRL_BYPASS_REV, 1);

	{
		static const char *const labels[8] = {
			"MX", "PRD", "DEC", "DMP", "SHP", "DIF", "MOD", "EQ"
		};
		static const int ids[8] = {
			STEROID_CTRL_REV_MX, STEROID_CTRL_REV_PRD,
			STEROID_CTRL_REV_DEC, STEROID_CTRL_REV_DMP,
			STEROID_CTRL_REV_SHP, STEROID_CTRL_REV_DIF,
			STEROID_CTRL_REV_MOD, STEROID_CTRL_REV_EQ
		};
		double norms[8] = {
			fx->rev_mix / 100.0,
			fx->rev_predelay_ms / 200.0,
			(fx->rev_decay_sec - 0.2) / 11.8,
			fx->rev_damp / 100.0,
			fx->rev_shape / 100.0,
			fx->rev_diff / 100.0,
			fx->rev_mod / 100.0,
			fx->rev_eq / 100.0,
		};
		for (int i = 0; i < 8; i++) {
			int kx = 318 + i * 32;
			int ky = 369;
			int id = ids[i];
			st->rects[id] = (steroid_rect_t){ kx, ky, 14, 14 };
			draw_rotary_knob(kx, ky, 14, norms[i], rev_byp,
				st->hover_ctrl == id, st->active_ctrl == id);
			draw_text_4x5(labels[i], kx + 16, ky + 5,
				rev_byp ? STEROID_COL_INK_MUTED : STEROID_COL_INK_DARK);
		}
	}
}

static void draw_tooltip(const steroid_ui_state_t *st, const song_sample_t *smp)
{
	int ctrl = (st->active_ctrl != STEROID_CTRL_NONE) ? st->active_ctrl : st->tooltip_ctrl;
	char buf[64];
	steroid_rect_t anchor;
	int tw, tip_w, tip_h, tx, ty;

	if (!st->tooltip_visible && st->active_ctrl == STEROID_CTRL_NONE)
		return;
	if (ctrl <= STEROID_CTRL_NONE || ctrl >= STEROID_CTRL_COUNT)
		return;

	steroid_ui_format_readout(ctrl, smp, buf, sizeof(buf));
	if (!buf[0])
		return;

	anchor = st->rects[ctrl];
	if (anchor.w <= 0 || anchor.h <= 0)
		return;

	tw = measure_5x7(buf);
	tip_w = tw + 8;
	tip_h = 13;

	tx = anchor.x + (anchor.w - tip_w) / 2;
	ty = anchor.y - tip_h - 3;
	if (ty < RACK_Y0 + 2)
		ty = anchor.y + anchor.h + 3;

	if (tx < RACK_X0 + 2)
		tx = RACK_X0 + 2;
	if (tx + tip_w > RACK_X0 + RACK_W - 2)
		tx = RACK_X0 + RACK_W - 2 - tip_w;
	if (ty + tip_h > RACK_Y0 + RACK_H - 2)
		ty = RACK_Y0 + RACK_H - 2 - tip_h;

	px_rect(tx, ty, tip_w, tip_h, STEROID_COL_TIP_BG);
	px_box(tx, ty, tip_w, tip_h, STEROID_COL_TIP_BORDER);
	draw_text_5x7(buf, tx + 4, ty + 3, STEROID_COL_TIP_TEXT);
}

/* --------------------------------------------------------------------- */

void steroid_ui_draw_rack(int sample_id)
{
	steroid_ui_state_t *st = &g_ui_state;
	const song_sample_t *smp = NULL;
	steroid_sample_fx_t fallback_fx;
	const steroid_sample_fx_t *fx;

	if (!rack_ovl_inited) {
		vgamem_ovl_alloc(&rack_ovl);
		rack_ovl_inited = 1;
	}

	if (current_song && sample_id >= 1 && sample_id < MAX_SAMPLES) {
		smp = &current_song->samples[sample_id];
		fx = &smp->steroid_fx;
	} else {
		steroid_fx_init_defaults(&fallback_fx);
		fx = &fallback_fx;
	}

	st->sample_id = sample_id;
	st->rack_rect = (steroid_rect_t){ RACK_X0, RACK_Y0, RACK_W, RACK_H };

	vgamem_ovl_clear(&rack_ovl, STEROID_COL_PANEL_BG);

	draw_panel_eq_db(st, fx);
	draw_panel_pitch_shift(st, smp, fx);
	draw_panel_old_functions(st, smp);
	draw_panel_echo_reverb(st, fx);
	draw_tooltip(st, smp);

	vgamem_ovl_apply(&rack_ovl);
}
