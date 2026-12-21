/*
 * osd.c - BMCoco's on-screen display: menus, file browser, text entry.
 *
 * Text is drawn with the CoCo 3's GIME character set (from XRoar), each
 * character 16x10 pixels in a 640x240 area: 40 columns by 24 rows, like a
 * CoCo 3 WIDTH 40 screen, and coloured like the VDG's green text screen.
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#include "top-config.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "hkbd.h"
#include "tcc1014/font-gime.h"

#include "../host.h"
#include "bmcoco.h"
#include "osd.h"

#define OSD_W 640
#define OSD_H 240
#define CELL_W 16
#define CELL_H 10

/* RGB565 colours, after the VDG's. */
#define C_BLACK   0x0000
#define C_GREEN   0x0fe1  /* bright green: text */
#define C_DKGREEN 0x0400  /* dark green: labels and hints */
#define C_ORANGE  0xfc00  /* the selection */
#define C_RED     0xf800
#define C_DKRED   0x5000  /* the disk light, off */

#define REPEAT_DELAY 0.40
#define REPEAT_RATE  0.06

static int is_open;
static int closing;

static void flush_input(void);

/* ---- Drawing --------------------------------------------------------------- */

static uint16_t *osd_fb(int *pitch)
{
	return bmcoco_framebuffer(pitch);
}

/* Rows 0-9 of the GIME's 8x12 glyphs; each pixel is drawn two wide. */
static void draw_char_at(uint16_t *fb, int pitch, int x, int y, unsigned char c,
                         uint16_t fg, uint16_t bg)
{
	const unsigned char *glyph;
	int row, col;
	if (c >= 0x80 || c < 0x20)
		c = '?';
	glyph = &font_gime[c * 12];
	for (row = 0; row < CELL_H; row++) {
		uint16_t *p = fb + (y + row) * pitch + x;
		unsigned bits = glyph[row];
		/* The GIME shows '_' as a left arrow and '^' as an up arrow;
		   file names want the ASCII characters. */
		if (c == '_')
			bits = row == 8 ? 0xfc : 0;
		else if (c == '^')
			bits = row == 1 ? 0x10 : row == 2 ? 0x28 : row == 3 ? 0x44 : 0;
		for (col = 0; col < 8; col++) {
			uint16_t colour = (bits & (0x80 >> col)) ? fg : bg;
			p[0] = colour;
			p[1] = colour;
			p += 2;
		}
	}
}

/* The disk line and notifications, drawn over the picture: with the
   picture on its side (rotation 90 or 270) its pixels are twice as wide
   as they are high, not twice as high as wide, so each of the glyph's
   pixels is drawn one wide and two high. */
static int ov_px = 2, ov_py = 1, ov_cw = CELL_W, ov_ch = CELL_H;

void osd_overlay_portrait(int on)
{
	ov_px = on ? 1 : 2;
	ov_py = on ? 2 : 1;
	ov_cw = 8 * ov_px;
	ov_ch = CELL_H * ov_py;
}

static void draw_overlay_char(uint16_t *fb, int pitch, int x, int y, unsigned char c,
                              uint16_t fg, uint16_t bg)
{
	const unsigned char *glyph;
	int row, col, i, j;
	if (c >= 0x80 || c < 0x20)
		c = '?';
	glyph = &font_gime[c * 12];
	for (row = 0; row < CELL_H; row++) {
		unsigned bits = glyph[row];
		if (c == '_')
			bits = row == 8 ? 0xfc : 0;
		else if (c == '^')
			bits = row == 1 ? 0x10 : row == 2 ? 0x28 : row == 3 ? 0x44 : 0;
		for (j = 0; j < ov_py; j++) {
			uint16_t *p = fb + (y + row * ov_py + j) * pitch + x;
			for (col = 0; col < 8; col++) {
				uint16_t colour = (bits & (0x80 >> col)) ? fg : bg;
				for (i = 0; i < ov_px; i++)
					*p++ = colour;
			}
		}
	}
}

static void put_text(int col, int row, const char *text, uint16_t fg, uint16_t bg)
{
	int pitch;
	uint16_t *fb = osd_fb(&pitch);
	for (; *text != '\0' && col < OSD_COLS; text++, col++) {
		if (col >= 0)
			draw_char_at(fb, pitch, col * CELL_W, row * CELL_H,
			             (unsigned char) *text, fg, bg);
	}
}

static void fill_row(int row, uint16_t bg)
{
	int pitch, y, x;
	uint16_t *fb = osd_fb(&pitch);
	for (y = row * CELL_H; y < (row + 1) * CELL_H; y++)
		for (x = 0; x < OSD_W; x++)
			fb[y * pitch + x] = bg;
}

static void clear_screen(void)
{
	int row;
	for (row = 0; row < OSD_ROWS; row++)
		fill_row(row, C_BLACK);
}

/* Text of at most WIDTH characters, cut with "..." if longer. */
static void fit(char *dst, size_t size, const char *src, int width)
{
	size_t len = strlen(src);
	if (width < 0)
		width = 0;
	if ((int) len <= width) {
		snprintf(dst, size, "%s", src);
	} else if (width > 3) {
		snprintf(dst, size, "%.*s...", width - 3, src);
	} else {
		snprintf(dst, size, "%.*s", width, src);
	}
}

static void put_centred(int row, const char *text, uint16_t fg, uint16_t bg)
{
	char line[OSD_COLS + 1];
	fit(line, sizeof(line), text, OSD_COLS);
	put_text((OSD_COLS - (int) strlen(line)) / 2, row, line, fg, bg);
}

static void draw_frame(const char *title, const char *hint)
{
	clear_screen();
	fill_row(0, C_GREEN);
	put_centred(0, title, C_BLACK, C_GREEN);
	if (hint != NULL)
		put_centred(OSD_ROWS - 1, hint, C_DKGREEN, C_BLACK);
}

/* ---- The start-up screen ------------------------------------------------------ */

/* A glyph of the GIME's font (rows 0-9), each of its pixels drawn
   2 * SCALE wide (the OSD's pixels are half as wide as tall) and SCALE
   tall, in FG only. */
static void draw_big_char(uint16_t *fb, int pitch, int x, int y, unsigned char c,
                          int scale, uint16_t fg)
{
	const unsigned char *glyph;
	int row, col, i, j;
	if (c >= 0x80 || c < 0x20)
		return;
	glyph = &font_gime[c * 12];
	for (row = 0; row < CELL_H; row++)
		for (col = 0; col < 8; col++)
			if (glyph[row] & (0x80 >> col))
				for (i = 0; i < scale; i++)
					for (j = 0; j < 2 * scale; j++)
						fb[(y + row * scale + i) * pitch + x + col * 2 * scale + j] = fg;
}

static void draw_big_text(int y, const char *text, int scale, uint16_t fg)
{
	int pitch, x = (OSD_W - (int) strlen(text) * CELL_W * scale) / 2;
	uint16_t *fb = osd_fb(&pitch);
	for (; *text != '\0'; text++, x += CELL_W * scale)
		draw_big_char(fb, pitch, x, y, (unsigned char) *text, scale, fg);
}

void osd_splash(const char *version, const char *status)
{
	/* The VDG's eight colours (as in the web UI), under the name: green,
	   yellow, blue, red, buff, cyan, magenta, orange. */
	static const uint16_t vdg[8] = {
		0x3706, 0xf76b, 0x4aff, 0xe1c7, 0xf79c, 0x2eb4, 0xf27e, 0xfbc3
	};
	int pitch, i, x, y, left = (OSD_W - 6 * CELL_W * 4) / 2;
	uint16_t *fb = osd_fb(&pitch);
	char line[OSD_COLS + 1];
	clear_screen();
	draw_big_text(50, "BMCoco", 4, C_GREEN);
	for (i = 0; i < 8; i++)
		for (y = 100; y < 110; y++)
			for (x = left + i * 48; x < left + (i + 1) * 48; x++)
				fb[y * pitch + x] = vdg[i];
	fit(line, sizeof line, version, OSD_COLS);
	draw_big_text(130, line, 1, C_GREEN);
	fit(line, sizeof line, status, OSD_COLS);
	draw_big_text(160, line, 1, C_ORANGE);
	bmcoco_osd_view(TRUE);
}

/* ---- Opening and closing ------------------------------------------------------ */

void osd_open(void)
{
	if (is_open)
		return;
	is_open = TRUE;
	closing = FALSE;
	flush_input();
	clear_screen();
	bmcoco_osd_view(TRUE);
}

void osd_close(void)
{
	if (!is_open)
		return;
	is_open = FALSE;
	closing = FALSE;
	flush_input();
	clear_screen();
	bmcoco_osd_view(FALSE);
}

int osd_is_open(void)
{
	return is_open;
}

int osd_closing(void)
{
	return closing;
}

/* ---- Input --------------------------------------------------------------------- */

/* Characters for keys when XRoar's keyboard tables aren't set up (US). */
static int us_char(int usage, int shift)
{
	static const char normal[] = "1234567890\n\033\b\t -=[]\\#;'`,./";
	static const char shifted[] = "!@#$%^&*()\n\033\b\t _+{}|~:\"~<>?";
	if (usage >= 0x04 && usage <= 0x1d)
		return (shift ? 'A' : 'a') + usage - 0x04;
	if (usage >= 0x1e && usage <= 0x38) {
		int c = (shift ? shifted : normal)[usage - 0x1e];
		return c >= ' ' ? c : 0;
	}
	return 0;
}

/* The character a key types, using XRoar's table for the keyboard layout
   set with keyboard= in cmdline.txt. */
static int key_char(int usage)
{
	unsigned mods = host_key_modifiers();
	int shift = (mods & 0x22) != 0;
	int altgr = (mods & 0x40) != 0;
	int level = (shift ? HK_LEVEL_SHIFT : 0) | (altgr ? HK_LEVEL_ALTGR : 0);
	unsigned sym;
	if (usage < 0 || usage >= HK_NUM_SCANCODES)
		return 0;
	if (mods & 0x11)  /* Ctrl */
		return 0;
	sym = hkbd.code_to_sym[level][usage];
	if (sym >= 0x20 && sym < 0x7f)
		return (int) sym;
	if (sym == 0 && !altgr)
		return us_char(usage, shift);
	return 0;
}

static int map_usage(int usage)
{
	switch (usage) {
	case USAGE_UP: return OSD_KEY_UP;
	case USAGE_DOWN: return OSD_KEY_DOWN;
	case USAGE_LEFT: return OSD_KEY_LEFT;
	case USAGE_RIGHT: return OSD_KEY_RIGHT;
	case USAGE_PAGEUP: return OSD_KEY_PGUP;
	case USAGE_PAGEDOWN: return OSD_KEY_PGDN;
	case USAGE_HOME: return OSD_KEY_HOME;
	case USAGE_END: return OSD_KEY_END;
	case USAGE_RETURN:
	case USAGE_KP_ENTER: return OSD_KEY_ENTER;
	case USAGE_ESCAPE: return OSD_KEY_BACK;
	case USAGE_BACKSPACE: return OSD_KEY_BACKSPACE;
	case USAGE_DELETE: return OSD_KEY_DELETE;
	case KEY_MENU: return OSD_KEY_MENU;
	default: return key_char(usage);
	}
}

/* The menu also takes the GPIO joysticks, as two more pads: their
   directions move and fire chooses (A). */
#define MENU_PADS (HOST_PADS + 2)

static int pad_state(int pad)
{
	int gpio, state = 0;
	if (pad < HOST_PADS)
		return host_pad_state(pad);
	gpio = host_gpio_joystick(pad - HOST_PADS);
	if (gpio & HOST_JOY_UP) state |= HOST_PAD_UP;
	if (gpio & HOST_JOY_DOWN) state |= HOST_PAD_DOWN;
	if (gpio & HOST_JOY_LEFT) state |= HOST_PAD_LEFT;
	if (gpio & HOST_JOY_RIGHT) state |= HOST_PAD_RIGHT;
	if (gpio & HOST_JOY_FIRE) state |= HOST_PAD_A;
	return state;
}

static int pad_last[MENU_PADS];
static int repeat_usage = -1;
static int repeat_pad_key = OSD_KEY_NONE;
static double repeat_next;

/* Gamepad buttons that were pressed since last time, as OSD keys. */
static int read_pads(double now)
{
	int pad;
	for (pad = 0; pad < MENU_PADS; pad++) {
		int state = pad_state(pad);
		int pressed;
		if (state < 0)
			state = 0;
		pressed = state & ~pad_last[pad];
		pad_last[pad] = state;
		if ((pressed & HOST_PAD_HOME)
		    || ((pressed & (HOST_PAD_SELECT | HOST_PAD_START))
		        && (state & HOST_PAD_SELECT) && (state & HOST_PAD_START)))
			return OSD_KEY_MENU;
		if (pressed & HOST_PAD_A)
			return OSD_KEY_ENTER;
		if (pressed & HOST_PAD_B)
			return OSD_KEY_BACK;
		if (pressed & HOST_PAD_L)
			return OSD_KEY_PGUP;
		if (pressed & HOST_PAD_R)
			return OSD_KEY_PGDN;
		if (pressed & (HOST_PAD_UP | HOST_PAD_DOWN | HOST_PAD_LEFT | HOST_PAD_RIGHT)) {
			repeat_pad_key = (pressed & HOST_PAD_UP) ? OSD_KEY_UP
			                 : (pressed & HOST_PAD_DOWN) ? OSD_KEY_DOWN
			                 : (pressed & HOST_PAD_LEFT) ? OSD_KEY_LEFT
			                 : OSD_KEY_RIGHT;
			repeat_usage = -1;
			repeat_next = now + REPEAT_DELAY;
			return repeat_pad_key;
		}
	}
	return OSD_KEY_NONE;
}

static int pad_direction_held(int key)
{
	int pad, bit;
	switch (key) {
	case OSD_KEY_UP: bit = HOST_PAD_UP; break;
	case OSD_KEY_DOWN: bit = HOST_PAD_DOWN; break;
	case OSD_KEY_LEFT: bit = HOST_PAD_LEFT; break;
	case OSD_KEY_RIGHT: bit = HOST_PAD_RIGHT; break;
	default: return FALSE;
	}
	for (pad = 0; pad < MENU_PADS; pad++) {
		int state = pad_state(pad);
		if (state > 0 && (state & bit))
			return TRUE;
	}
	return FALSE;
}

/* Forgets gamepad presses, so they don't act when pads count again. */
static void flush_pads(void)
{
	int pad;
	for (pad = 0; pad < MENU_PADS; pad++) {
		int state = pad_state(pad);
		pad_last[pad] = state < 0 ? 0 : state;
	}
}

/* Empties the input queues, so keys pressed before don't act in the menu
   (or in the emulator, after it). */
static void flush_input(void)
{
	int usage, pressed, pad;
	while (host_key_event(&usage, &pressed))
		;
	for (pad = 0; pad < MENU_PADS; pad++) {
		int state = pad_state(pad);
		pad_last[pad] = state < 0 ? 0 : state;
	}
	repeat_usage = -1;
	repeat_pad_key = OSD_KEY_NONE;
}

/* One look at the keyboard and gamepads. */
static int poll_input(int pads)
{
	int usage, pressed, key;
	double now = host_time();

	if (bmcoco_pending_requests()) {
		closing = TRUE;
		return OSD_KEY_MENU;
	}
	while (host_key_event(&usage, &pressed)) {
		if (!pressed) {
			if (usage == repeat_usage)
				repeat_usage = -1;
			continue;
		}
		if (usage == USAGE_POWER) {
			/* Shut Down, as during play (platform.c). */
			bmcoco_request_power(1);
			closing = TRUE;
			return OSD_KEY_MENU;
		}
		key = map_usage(usage);
		if (key == OSD_KEY_NONE)
			continue;
		repeat_usage = usage;
		repeat_pad_key = OSD_KEY_NONE;
		repeat_next = now + REPEAT_DELAY;
		if (key == OSD_KEY_MENU)
			closing = TRUE;
		return key;
	}
	if (pads) {
		key = read_pads(now);
		if (key != OSD_KEY_NONE) {
			if (key == OSD_KEY_MENU)
				closing = TRUE;
			return key;
		}
	}
	if (now >= repeat_next) {
		if (repeat_usage >= 0 && host_key_down(repeat_usage)) {
			key = map_usage(repeat_usage);
			repeat_next = now + REPEAT_RATE;
			/* Only movement and deleting repeat. */
			if (key >= OSD_KEY_UP && key != OSD_KEY_ENTER && key != OSD_KEY_BACK
			    && key != OSD_KEY_MENU)
				return key;
		} else if (pads && repeat_pad_key != OSD_KEY_NONE
		           && pad_direction_held(repeat_pad_key)) {
			repeat_next = now + REPEAT_RATE;
			return repeat_pad_key;
		}
	}
	return OSD_KEY_NONE;
}

int osd_poll_key(int pads)
{
	int key;
	if (closing)
		return OSD_KEY_MENU;
	key = poll_input(pads);
	if (key == OSD_KEY_NONE) {
		/* Waits for the next display refresh. */
		bmcoco_idle();
		host_video_present(TRUE);
		if (!pads)
			flush_pads();
	}
	return key;
}

int osd_read_key(void)
{
	for (;;) {
		int key = osd_poll_key(TRUE);
		if (key != OSD_KEY_NONE)
			return key;
	}
}

/* ---- Menus ----------------------------------------------------------------------- */

#define LIST_TOP 2
#define LIST_ROWS (OSD_ROWS - 4)

static int selectable(const struct osd_item *item)
{
	return !(item->flags & OSD_ITEM_LABEL);
}

static void draw_item(int row, const struct osd_item *item, int highlight)
{
	char line[OSD_COLS + 1], text[OSD_COLS + 1], value[OSD_COLS + 1];
	int text_width, value_len = 0, col = 1;
	uint16_t fg = item->flags & OSD_ITEM_LABEL ? C_DKGREEN : C_GREEN;
	uint16_t bg = C_BLACK;

	if (highlight) {
		fg = C_BLACK;
		bg = C_ORANGE;
	}
	memset(line, ' ', OSD_COLS);
	line[OSD_COLS] = '\0';

	if (item->flags & OSD_ITEM_CHECK) {
		memcpy(line + col, item->flags & OSD_ITEM_CHECKED ? "[X] " : "[ ] ", 4);
		col += 4;
	}
	if (item->value != NULL) {
		fit(value, sizeof(value), item->value, OSD_COLS / 2);
		value_len = (int) strlen(value);
	}
	if (item->flags & OSD_ITEM_SUBMENU)
		value_len = value_len > 0 ? value_len + 2 : 1;
	text_width = OSD_COLS - 1 - col - (value_len > 0 ? value_len + 1 : 0);
	fit(text, sizeof(text), item->text, text_width);
	memcpy(line + col, text, strlen(text));
	if (item->value != NULL)
		memcpy(line + OSD_COLS - 1 - value_len, value, strlen(value));
	if (item->flags & OSD_ITEM_SUBMENU)
		line[OSD_COLS - 2] = '>';

	put_text(0, row, line, fg, bg);
}

static int (*menu_changed)(void);

void osd_menu_refresh(int (*changed)(void))
{
	menu_changed = changed;
}

int osd_menu(const char *title, const struct osd_item *items, int n, int *selected)
{
	int sel = selected != NULL ? *selected : 0;
	int top = 0;

	if (n <= 0)
		return -1;
	if (sel < 0 || sel >= n)
		sel = 0;
	/* Start on something that can be chosen. */
	if (!selectable(&items[sel])) {
		int i;
		for (i = 0; i < n && !selectable(&items[(sel + i) % n]); i++)
			;
		sel = (sel + i) % n;
	}

	for (;;) {
		int i, key, step = 0;

		if (sel < top)
			top = sel;
		if (sel >= top + LIST_ROWS)
			top = sel - LIST_ROWS + 1;

		draw_frame(title, "Enter: choose   Esc: back   F12: close");
		for (i = 0; i < LIST_ROWS && top + i < n; i++)
			draw_item(LIST_TOP + i, &items[top + i], top + i == sel);
		if (top > 0)
			put_text(OSD_COLS - 1, LIST_TOP - 1, "^", C_DKGREEN, C_BLACK);
		if (top + LIST_ROWS < n)
			put_text(OSD_COLS - 1, LIST_TOP + LIST_ROWS, "v", C_DKGREEN, C_BLACK);

		do {
			key = osd_poll_key(TRUE);
		} while (key == OSD_KEY_NONE && (menu_changed == NULL || !menu_changed()));
		if (key == OSD_KEY_NONE)
			continue;   /* an item changed: draw it again */
		switch (key) {
		case OSD_KEY_UP: step = -1; break;
		case OSD_KEY_DOWN: step = 1; break;
		case OSD_KEY_PGUP: step = -LIST_ROWS; break;
		case OSD_KEY_PGDN: step = LIST_ROWS; break;
		case OSD_KEY_HOME: sel = -1; step = 1; break;
		case OSD_KEY_END: sel = n; step = -1; break;
		case ' ':
		case OSD_KEY_ENTER:
		case OSD_KEY_RIGHT:
			if (key == OSD_KEY_RIGHT && !(items[sel].flags & OSD_ITEM_SUBMENU))
				break;
			/* Space ticks a [ ] item, as in a PC's setup screens. */
			if (key == ' ' && !(items[sel].flags & OSD_ITEM_CHECK))
				break;
			if (selected != NULL)
				*selected = sel;
			return items[sel].id;
		case OSD_KEY_BACK:
		case OSD_KEY_LEFT:
		case OSD_KEY_BACKSPACE:
		case OSD_KEY_MENU:
			if (selected != NULL)
				*selected = sel;
			return -1;
		default:
			/* A letter jumps to the next item starting with it. */
			if (key > ' ' && key < 0x7f) {
				for (i = 1; i <= n; i++) {
					int j = (sel + i) % n;
					if (selectable(&items[j])
					    && tolower((unsigned char) items[j].text[0]) == tolower(key)) {
						sel = j;
						break;
					}
				}
			}
			break;
		}
		if (step != 0) {
			/* Moves by STEP, then on to the nearest item that can be
			   chosen, staying within the list. */
			int dir = step > 0 ? 1 : -1;
			int target = sel + step;
			if (target < 0)
				target = 0;
			if (target >= n)
				target = n - 1;
			while (target >= 0 && target < n && !selectable(&items[target]))
				target += dir;
			if (target < 0 || target >= n) {
				target = sel + step;
				dir = -dir;
				if (target < 0)
					target = 0;
				if (target >= n)
					target = n - 1;
				while (target >= 0 && target < n && !selectable(&items[target]))
					target += dir;
			}
			if (target >= 0 && target < n)
				sel = target;
		}
	}
}

int osd_choose(const char *title, const char *const choices[], int current)
{
	struct osd_item items[64];
	int n, sel = current;
	for (n = 0; choices[n] != NULL && n < 64; n++) {
		items[n].text = choices[n];
		items[n].value = n == current ? "*" : NULL;
		items[n].flags = 0;
		items[n].id = n;
	}
	return osd_menu(title, items, n, &sel);
}

int osd_edit(const char *title, char *text, size_t size, int secret)
{
	char buf[128];
	size_t len;
	(void) secret;  /* shown while typed, so it can be checked */
	snprintf(buf, sizeof(buf), "%s", text);
	if (size > sizeof(buf))
		size = sizeof(buf);
	len = strlen(buf);

	for (;;) {
		char line[OSD_COLS + 1];
		int key;
		const char *shown = buf;
		/* The end of the text, if it's too long for the line. */
		if (len > OSD_COLS - 4)
			shown = buf + len - (OSD_COLS - 4);
		draw_frame(title, "Enter: OK   Esc: cancel");
		snprintf(line, sizeof(line), "%s_", shown);
		put_text(2, 5, line, C_GREEN, C_BLACK);

		key = osd_read_key();
		if (key == OSD_KEY_ENTER) {
			snprintf(text, size, "%s", buf);
			return 1;
		}
		if (key == OSD_KEY_BACK || key == OSD_KEY_MENU)
			return 0;
		if (key == OSD_KEY_BACKSPACE || key == OSD_KEY_LEFT) {
			if (len > 0)
				buf[--len] = '\0';
		} else if (key == OSD_KEY_DELETE) {
			len = 0;
			buf[0] = '\0';
		} else if (key >= ' ' && key < 0x7f && len + 1 < size) {
			buf[len++] = (char) key;
			buf[len] = '\0';
		}
	}
}

/* Word wraps TEXT into lines of at most WIDTH characters; returns how many
   lines were drawn from ROW on. */
static int draw_wrapped(int row, int max_rows, const char *text, uint16_t fg)
{
	int drawn = 0;
	while (*text != '\0' && drawn < max_rows) {
		char line[OSD_COLS + 1];
		int len = (int) strcspn(text, "\n");
		int width = OSD_COLS - 2;
		if (len > width) {
			int cut = width;
			while (cut > 0 && text[cut] != ' ')
				cut--;
			len = cut > 0 ? cut : width;
		}
		snprintf(line, sizeof(line), "%.*s", len, text);
		put_text(1, row + drawn, line, fg, C_BLACK);
		drawn++;
		text += len;
		if (*text == ' ' || *text == '\n')
			text++;
	}
	return drawn;
}

void osd_message(const char *text, int wait)
{
	int was_open = is_open;
	if (!was_open)
		osd_open();
	draw_frame("BMCoco", wait ? "Press any key" : NULL);
	draw_wrapped(5, OSD_ROWS - 7, text, C_GREEN);
	if (wait) {
		osd_read_key();
	} else {
		/* Make sure it's on the screen before something slow happens. */
		host_video_present(TRUE);
		host_video_present(TRUE);
	}
	if (!was_open && wait)
		osd_close();
}

void osd_show_text(const char *title, const char *text, const char *hint)
{
	draw_frame(title, hint);
	draw_wrapped(LIST_TOP, LIST_ROWS, text, C_GREEN);
}

void osd_info(const char *title, const char *text)
{
	osd_show_text(title, text, "Press any key");
	osd_read_key();
}

int osd_confirm(const char *title, const char *question)
{
	struct osd_item items[4] = {
		{question, NULL, OSD_ITEM_LABEL, -1},
		{"", NULL, OSD_ITEM_LABEL, -1},
		{"Yes", NULL, 0, 1},
		{"No", NULL, 0, 0},
	};
	int sel = 3;
	return osd_menu(title, items, 4, &sel) == 1;
}

/* ---- File browser ------------------------------------------------------------- */

struct entry {
	char *name;
	int is_dir;
};

static int compare_entries(const void *a, const void *b)
{
	const struct entry *ea = a, *eb = b;
	if (ea->is_dir != eb->is_dir)
		return eb->is_dir - ea->is_dir;
	return strcasecmp(ea->name, eb->name);
}

static int has_ext(const char *name, const char *const exts[])
{
	const char *dot = strrchr(name, '.');
	int i;
	if (exts == NULL)
		return TRUE;
	if (dot == NULL)
		return FALSE;
	for (i = 0; exts[i] != NULL; i++)
		if (strcasecmp(dot + 1, exts[i]) == 0)
			return TRUE;
	return FALSE;
}

static void join_path(char *out, size_t size, const char *dir, const char *name)
{
	size_t len = strlen(dir);
	if (len > 0 && dir[len - 1] == '/')
		snprintf(out, size, "%s%s", dir, name);
	else
		snprintf(out, size, "%s/%s", dir, name);
}

static void parent_dir(char *dir)
{
	char *slash;
	size_t len = strlen(dir);
	while (len > 1 && dir[len - 1] == '/')
		dir[--len] = '\0';
	slash = strrchr(dir, '/');
	if (slash == NULL)
		strcpy(dir, "/");
	else if (slash == dir)
		dir[1] = '\0';
	else
		*slash = '\0';
}

/* Reads DIR into a sorted list; returns how many entries, or -1. */
static int read_dir(const char *dir, const char *const exts[], struct entry **out)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	struct entry *list = NULL;
	int n = 0, cap = 0;
	if (d == NULL)
		return -1;
	while ((de = readdir(d)) != NULL) {
		char path[512];
		struct stat st;
		int is_dir;
		if (de->d_name[0] == '.')
			continue;
		join_path(path, sizeof(path), dir, de->d_name);
		is_dir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
		if (!is_dir && !has_ext(de->d_name, exts))
			continue;
		if (n == cap) {
			struct entry *bigger;
			cap = cap ? cap * 2 : 64;
			bigger = realloc(list, cap * sizeof(*list));
			if (bigger == NULL)
				break;
			list = bigger;
		}
		list[n].name = strdup(de->d_name);
		list[n].is_dir = is_dir;
		if (list[n].name == NULL)
			break;
		n++;
	}
	closedir(d);
	qsort(list, n, sizeof(*list), compare_entries);
	*out = list;
	return n;
}

static void free_entries(struct entry *list, int n)
{
	int i;
	for (i = 0; i < n; i++)
		free(list[i].name);
	free(list);
}

/* ---- Drives ---------------------------------------------------------------- */

/* While a USB stick is in, each folder has a <Drives> entry, for a page
   listing the SD card and the sticks; ".." at a drive's top folder goes
   there too. DIR is set to DRIVES_PAGE, which no path can be, for it. */
#define DRIVES_PAGE "<drives>"

/* The same folder, ignoring case and slashes at the end. */
static int same_dir(const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b);
	while (la > 1 && a[la - 1] == '/')
		la--;
	while (lb > 1 && b[lb - 1] == '/')
		lb--;
	return la == lb && strncasecmp(a, b, la) == 0;
}

static int any_usb_stick(void)
{
	int n;
	for (n = 0; n < HOST_USB_STICKS; n++)
		if (host_usb_stick(n) != 0)
			return TRUE;
	return FALSE;
}

/* Drive 0 is the SD card, 1 to 3 the sticks. */
static const char *const drive_label[HOST_USB_STICKS + 1] = {"SD:", "USB:", "USB2:", "USB3:"};

static const char *drive_dir(int drive)
{
	return drive == 0 ? bmcoco_sd_root() : host_usb_root(drive - 1);
}

/* The drive whose top folder DIR is, or -1. */
static int root_drive(const char *dir)
{
	int n;
	if (same_dir(dir, bmcoco_sd_root()) || same_dir(dir, "/") || same_dir(dir, "SD:/"))
		return 0;
	for (n = 0; n < HOST_USB_STICKS; n++)
		if (same_dir(dir, host_usb_root(n)))
			return n + 1;
	return -1;
}

/* The page listing the drives. Returns FALSE if Esc was pressed. */
static int browse_drives(const char *title, char *dir, size_t dir_size, const char *came_from)
{
	struct osd_item items[HOST_USB_STICKS + 2];
	int n = 0, i, sel = 1, chosen;
	items[n++] = (struct osd_item){"Drives", NULL, OSD_ITEM_LABEL, -2};
	for (i = 0; i <= HOST_USB_STICKS; i++) {
		if (i > 0 && host_usb_stick(i - 1) == 0)
			continue;
		if (strcmp(drive_label[i], came_from) == 0)
			sel = n;
		items[n++] = (struct osd_item){drive_label[i], i == 0 ? "SD card" : "USB stick", 0, i};
	}
	chosen = osd_menu(title, items, n, &sel);
	if (chosen < 0)
		return FALSE;
	snprintf(dir, dir_size, "%s", drive_dir(chosen));
	return TRUE;
}

int osd_browse(const char *title, char *dir, size_t dir_size,
               const char *const exts[], char *path, size_t path_size)
{
	char came_from[256] = "";

	for (;;) {
		struct entry *list = NULL;
		struct osd_item *items;
		char heading[OSD_COLS * 2];
		int n, i, first, sel, chosen, drives = any_usb_stick();

		if (strcmp(dir, DRIVES_PAGE) == 0) {
			if (!drives)
				snprintf(dir, dir_size, "%s", bmcoco_sd_root());
			else if (!browse_drives(title, dir, dir_size, came_from))
				return 0;
			came_from[0] = '\0';
			continue;
		}

		n = read_dir(dir, exts, &list);
		if (n < 0) {
			if (!same_dir(dir, bmcoco_sd_root())) {
				/* Gone (the card changed or the stick was pulled out):
				   start again at the top of the card. */
				snprintf(dir, dir_size, "%s", bmcoco_sd_root());
				continue;
			}
			osd_message("Cannot read the SD card.", TRUE);
			return 0;
		}

		/* The folder, "..", <Drives> while a stick is in, then the entries. */
		items = calloc(n + 3, sizeof(*items));
		if (items == NULL) {
			free_entries(list, n);
			return 0;
		}
		if (dir[0] == '/' && strcmp(bmcoco_sd_root(), "/") == 0 && drives)
			snprintf(heading, sizeof(heading), "SD:%s", dir);
		else
			snprintf(heading, sizeof(heading), "%s", dir);
		first = 0;
		items[first++] = (struct osd_item){heading, NULL, OSD_ITEM_LABEL, -2};
		items[first++] = (struct osd_item){"..", "<DIR>", 0, -3};
		if (drives)
			items[first++] = (struct osd_item){"<Drives>", NULL, 0, -4};
		sel = 1;
		for (i = 0; i < n; i++) {
			items[i + first].text = list[i].name;
			items[i + first].value = list[i].is_dir ? "<DIR>" : NULL;
			items[i + first].id = i;
			if (came_from[0] != '\0' && strcmp(list[i].name, came_from) == 0)
				sel = i + first;
		}
		if (n > 0 && sel == 1 && came_from[0] == '\0')
			sel = first;

		chosen = osd_menu(title, items, n + first, &sel);
		free(items);

		if (chosen == -1) {
			free_entries(list, n);
			return 0;
		}
		if (chosen == -4) {
			int drive = root_drive(dir);
			snprintf(came_from, sizeof(came_from), "%s", drive >= 0 ? drive_label[drive] : "");
			snprintf(dir, dir_size, "%s", DRIVES_PAGE);
			free_entries(list, n);
			continue;
		}
		if (chosen == -3) {
			char *slash;
			size_t len = strlen(dir);
			int drive = root_drive(dir);
			free_entries(list, n);
			if (drive >= 0) {
				/* The top of a drive: the drives, if there is a stick. */
				if (drives) {
					snprintf(came_from, sizeof(came_from), "%s", drive_label[drive]);
					snprintf(dir, dir_size, "%s", DRIVES_PAGE);
				}
				continue;
			}
			while (len > 1 && dir[len - 1] == '/')
				dir[--len] = '\0';
			slash = strrchr(dir, '/');
			snprintf(came_from, sizeof(came_from), "%s", slash ? slash + 1 : "");
			parent_dir(dir);
			/* "USB:/games" goes up to "USB:/", not "USB:". */
			len = strlen(dir);
			if (len > 0 && dir[len - 1] == ':' && len + 1 < dir_size)
				strcat(dir, "/");
			continue;
		}
		if (list[chosen].is_dir) {
			char next[512];
			join_path(next, sizeof(next), dir, list[chosen].name);
			snprintf(dir, dir_size, "%s", next);
			came_from[0] = '\0';
			free_entries(list, n);
			continue;
		}
		join_path(path, path_size, dir, list[chosen].name);
		free_entries(list, n);
		return 1;
	}
}

/* ---- Notifications ------------------------------------------------------------ */

static char notify_text[OSD_COLS + 1];
static double notify_until;

void osd_notify(const char *text)
{
	fit(notify_text, sizeof(notify_text), text, OSD_COLS - 2);
	notify_until = host_time() + 3.0;
}

void osd_draw_notification(uint16_t *fb, int pitch_px, int w, int h)
{
	int len, x, y, i;
	if (notify_text[0] == '\0')
		return;
	if (host_time() > notify_until) {
		notify_text[0] = '\0';
		return;
	}
	len = (int) strlen(notify_text) + 2;
	if (len * ov_cw > w)
		len = w / ov_cw;
	x = (w - len * ov_cw) / 2;
	y = h - ov_ch - 4;
	if (x < 0 || y < 0 || len < 3)
		return;
	draw_overlay_char(fb, pitch_px, x, y, ' ', C_BLACK, C_GREEN);
	for (i = 0; i < len - 2; i++)
		draw_overlay_char(fb, pitch_px, x + (i + 1) * ov_cw, y,
		                  (unsigned char) notify_text[i], C_BLACK, C_GREEN);
	draw_overlay_char(fb, pitch_px, x + (len - 1) * ov_cw, y, ' ', C_BLACK, C_GREEN);
}

/* The disk activity line at the bottom left: a light (lit while the disk
   is being read or written) and TEXT, red for an error; what doesn't fit
   the picture's width is left off. */
void osd_draw_disk_status(uint16_t *fb, int pitch_px, int w, int h,
                          const char *text, int light, int error)
{
	int len = (int) strlen(text), x = 8, y = h - ov_ch - 4, row, col, i;
	uint16_t lamp = light ? C_RED : C_DKRED;
	if (x + (len + 3) * ov_cw > w)
		len = (w - x) / ov_cw - 3;
	if (y < 0 || len < 1)
		return;
	draw_overlay_char(fb, pitch_px, x, y, ' ', C_BLACK, C_BLACK);
	for (row = 2 * ov_py; row < ov_ch - 2 * ov_py; row++)
		for (col = 2 * ov_px; col < ov_cw - 2 * ov_px; col++)
			fb[(y + row) * pitch_px + x + col] = lamp;
	draw_overlay_char(fb, pitch_px, x + ov_cw, y, ' ', C_BLACK, C_BLACK);
	for (i = 0; i < len; i++)
		draw_overlay_char(fb, pitch_px, x + (i + 2) * ov_cw, y, (unsigned char) text[i],
		                  error ? C_RED : C_GREEN, C_BLACK);
	draw_overlay_char(fb, pitch_px, x + (len + 2) * ov_cw, y, ' ', C_BLACK, C_BLACK);
}
