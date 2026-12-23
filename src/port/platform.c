/*
 * BMA800XL - A bare metal Atari 800XL emulator for Raspberry Pi
 * Copyright (C) 2026 aminch <https://github.com/aminch>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Modified for BMCoco.
 *
 * platform.c - XRoar platform layer for BMCoco.
 *
 * XRoar is built from modules: a user interface module supplies the video
 * output, and can supply sound output, joysticks and file requesters. This
 * file is BMCoco's user interface module ("bmcoco"), with its video and
 * sound modules, on top of the Circle kernel services in src/host.h. It also
 * runs the emulator's main loop. Joysticks are in joystick.c, the menu in
 * menu.c and osd.c.
 *
 * Keyboard: XRoar's own host keyboard code takes USB HID usage codes, which
 * is what the kernel reports, so keys are passed straight to it; XRoar maps
 * them to the CoCo's matrix (or, with "typed characters" on, translates the
 * characters typed using the layout set by keyboard= in cmdline.txt).
 *
 * Timing: when the display refreshes at (close to) the emulated machine's
 * frame rate, every frame is shown on its own display refresh and the
 * emulator waits for vertical blank: scrolling is then perfectly smooth.
 * Otherwise the emulation is paced by a timer. Either way the sound is kept
 * in step by dropping or repeating a sample now and then.
 */

#include "top-config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sds.h"
#include "xalloc.h"

#include "ao.h"
#include "cart.h"
#include "events.h"
#include "hkbd.h"
#include "activity.h"
#include "imgfile.h"
#include "vdisk_fopen.h"
#undef fopen
#include "joystick.h"
#include "logging.h"
#include "machine.h"
#include "slist.h"
#include "module.h"
#include "part.h"
#include "romlist.h"
#include "sound.h"
#include "ui.h"
#include "vdisk.h"
#include "vdrive.h"
#include "vo.h"
#include "vo_render.h"
#include "wd279x.h"
#include "xroar.h"

#include "../host.h"
#include "bmcoco.h"
#include "dwserver.h"
#include "osd.h"
#include "web_requests.h"

/* ---- Settings ---------------------------------------------------------------- */

const char *bmcoco_sd_root(void)
{
	return host_option("root", "/");
}

static int option_on(const char *name, int default_value)
{
	const char *value = host_option(name, NULL);
	if (value == NULL || *value == '\0')
		return default_value;
	return strcmp(value, "1") == 0 || strcmp(value, "on") == 0
	    || strcmp(value, "yes") == 0 || strcmp(value, "true") == 0;
}

/* ---- Video ------------------------------------------------------------------- */

/* The frame buffer is big enough for XRoar's largest picture ("underscan"). */
#define FB_W 736
#define FB_H 288

/* The frame buffer shown (the menu draws in it too), FB_W wide and fb_rows
   high: FB_H, or FB_W if the picture can be turned on its side. */
static uint16_t *fb_pixels;
static int fb_pitch_px;
static int fb_rows = FB_H;

/* The picture can be turned (the rotate option, Video, Rotation),
   clockwise, for a game drawn on its side for a monitor turned on its
   side, as an arcade game's was (Glen Hewlett's Space Invaders, say):
   0, 90, 180 or 270 degrees. Turned, XRoar draws into pic_pixels, and each
   frame is turned into the frame buffer; 90 and 270 need the frame buffer
   square (FB_W x FB_W), and so a reboot to change to or from. */
static int rotation;
static uint16_t *pic_pixels;          /* where XRoar draws */
static uint16_t *pic_own;             /* its own buffer, when turned */

static struct vo_interface *bm_vo;
static int vp_w = 640, vp_h = 240;  /* XRoar's viewport */
static int vp_60hz;                  /* XRoar's 60 Hz scaling is on */
static int osd_view;                 /* the menu is showing */

static double refresh_rate = 60.0;   /* measured display refresh, Hz */
static double machine_rate = 0.0;    /* emulated frame rate, Hz */
static int vsync_lock;
static int turbo;

/* Frame rate tracking: emulated time between vertical syncs. */
static event_ticks last_vsync_tick;
static int have_vsync_tick;

uint16_t *bmcoco_framebuffer(int *pitch_px)
{
	*pitch_px = fb_pitch_px;
	return fb_pixels;
}

static int shown_height(void)
{
	return vp_60hz ? (vp_h * 5) / 6 : vp_h;
}

static int sideways(void)
{
	return rotation == 90 || rotation == 270;
}

/* The picture as shown, turned: W x H in the frame buffer. */
static void shown_size(int *w, int *h)
{
	*w = sideways() ? shown_height() : vp_w;
	*h = sideways() ? vp_w : shown_height();
}

static void apply_view(void)
{
	double aspect = (4.0 / 3.0) * host_option_double("aspect", 1.0);
	int w, h;
	shown_size(&w, &h);
	if (osd_view)
		host_video_set_view(0, 0, 640, 240, 4.0 / 3.0);
	else
		host_video_set_view(0, 0, w, h, sideways() ? 1.0 / aspect : aspect);
}

/* XRoar's picture (vp_w x shown_height() in pic_pixels) turned into the
   frame buffer. */
static void turn_picture(void)
{
	const uint16_t *src = pic_pixels;
	uint16_t *dst = fb_pixels;
	int w = vp_w, h = shown_height(), sp = fb_pitch_px, dp = fb_pitch_px, x, y;
	if (rotation == 0 || src == dst)
		return;
	for (y = 0; y < h; y++) {
		const uint16_t *s = src + y * sp;
		switch (rotation) {
		case 90:        /* (x, y) to (h - 1 - y, x) */
			for (x = 0; x < w; x++)
				dst[x * dp + (h - 1 - y)] = s[x];
			break;
		case 180:       /* to (w - 1 - x, h - 1 - y) */
			for (x = 0; x < w; x++)
				dst[(h - 1 - y) * dp + (w - 1 - x)] = s[x];
			break;
		default:        /* 270: to (y, w - 1 - x) */
			for (x = 0; x < w; x++)
				dst[(w - 1 - x) * dp + y] = s[x];
			break;
		}
	}
}

void bmcoco_osd_view(int on)
{
	osd_view = on;
	apply_view();
}

static void clear_framebuffer(void)
{
	int y;
	for (y = 0; y < fb_rows; y++)
		memset(fb_pixels + y * fb_pitch_px, 0, FB_W * 2);
	if (pic_own != NULL)
		memset(pic_own, 0, (size_t) FB_H * fb_pitch_px * 2);
}

int bmcoco_rotation(void)
{
	return rotation;
}

/* Turns the picture DEGREES clockwise (0, 90, 180, 270). Returns FALSE if
   that needs a reboot (on its side, the frame buffer must be square). */
int bmcoco_set_rotation(int degrees)
{
	int side = degrees == 90 || degrees == 270;
	if (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270)
		degrees = 0;
	if (side && fb_rows < FB_W)
		return FALSE;
	if (degrees != 0 && pic_own == NULL)
		pic_own = calloc((size_t) FB_H * fb_pitch_px, sizeof *pic_own);
	if (degrees != 0 && pic_own == NULL)
		return TRUE;    /* no memory: stays as it is */
	rotation = degrees;
	pic_pixels = rotation != 0 ? pic_own : fb_pixels;
	if (bm_vo != NULL)
		vo_render_set_buffer(bm_vo->renderer, pic_pixels);
	osd_overlay_portrait(side);
	clear_framebuffer();
	apply_view();
	return TRUE;
}

/* Times a few vertical blanks to find the display's refresh rate. */
static void measure_refresh_rate(void)
{
	enum { SKIP = 3, COUNT = 20 };
	double start = 0.0, rate;
	int i;
	for (i = 0; i < SKIP + COUNT; i++) {
		host_video_present(TRUE);
		if (i == SKIP - 1)
			start = host_time();
	}
	rate = COUNT / (host_time() - start);
	if (rate > 20.0 && rate < 250.0)
		refresh_rate = rate;
	LOG_PRINT("BMCoco: display refresh rate %.3f Hz\n", refresh_rate);
}

/* The first decision is logged, and every change after it. */
static int sync_decided;

static void update_sync_mode(void)
{
	const char *mode = host_option("vsync", "auto");
	int lock;
	if (strcmp(mode, "off") == 0 || strcmp(mode, "0") == 0)
		lock = FALSE;
	else if (strcmp(mode, "on") == 0 || strcmp(mode, "1") == 0)
		lock = TRUE;
	else {
		/* A 60 Hz display for an NTSC CoCo, 50 Hz for a PAL one;
		   anything else would run it noticeably fast or slow. */
		double ratio = machine_rate > 0.0 ? refresh_rate / machine_rate : 0.0;
		lock = ratio > 0.98 && ratio < 1.02;
	}
	if (lock != vsync_lock || !sync_decided) {
		sync_decided = TRUE;
		LOG_PRINT("BMCoco: display %.2f Hz, machine %.2f Hz, %s\n", refresh_rate,
		          machine_rate, lock ? "synchronised to the display" : "timer paced");
	}
	vsync_lock = lock;
}

/* Called at the emulated machine's vertical sync. */
static void track_machine_rate(void)
{
	event_ticks now = event_current_tick;
	if (have_vsync_tick) {
		event_ticks delta = now - last_vsync_tick;
		if (delta > 0) {
			double rate = (double) EVENT_TICK_RATE / (double) delta;
			/* Ignore odd frames (the VDG resyncing, mode changes). */
			if (rate > 45.0 && rate < 65.0) {
				int was_ntsc = machine_rate > 55.0;
				if (machine_rate == 0.0 || (rate > 55.0) != was_ntsc)
					machine_rate = rate;
				else
					machine_rate += (rate - machine_rate) * 0.01;
				if (machine_rate == rate) {
					/* A new machine, or NTSC/PAL changed: where the
					   host can set the video mode (the Pi 4), run the
					   display at the machine's rate, then time it. */
					if (host_display_match_rate(rate))
						measure_refresh_rate();
					update_sync_mode();
				}
			}
		}
	}
	last_vsync_tick = now;
	have_vsync_tick = TRUE;
}

static double last_present;

/* ---- Load ------------------------------------------------------------------ */

static void reset_pacing(void);

/* How long each frame takes to emulate and draw, against the display's
   refresh. Locked to the display, a frame that takes longer than one
   refresh waits for the next, which would halve the speed (and starve the
   sound) on a Pi too slow for what it's asked: then BMCoco stops waiting
   for the display and paces by the clock instead, as fast as the Pi can,
   until frames fit again. */
static double frame_start;        /* when the last present returned */
static double paced_sleep;        /* time spent sleeping in pace() since */
static double load_avg;           /* smoothed frame time / refresh period */
static int overloaded;
static double stats_start, stats_sum, stats_max;
static unsigned stats_frames, stats_late;

static int display_paces(void)
{
	return vsync_lock && !overloaded;
}

int bmcoco_overloaded(void)
{
	return overloaded;
}

void bmcoco_load(int *average, int *maximum)
{
	*average = (int) (load_avg * 100.0 + 0.5);
	*maximum = (int) (stats_max * 100.0 + 0.5);
}

static void measure_load(double now)
{
	double period = 1.0 / refresh_rate;
	double work = now - frame_start - paced_sleep;
	double load;
	paced_sleep = 0.0;
	if (frame_start == 0.0 || work < 0.0 || work > 0.25)
		return;  /* the first frame, or after the menu or a pause */
	load = work / period;
	load_avg += (load - load_avg) * 0.05;
	stats_sum += load;
	if (load > stats_max)
		stats_max = load;
	stats_frames++;
	if (load > 1.0)
		stats_late++;

	if (vsync_lock && !overloaded && load_avg > 0.97) {
		overloaded = TRUE;
		reset_pacing();
		LOG_PRINT("BMCoco: frames take %.1f ms, longer than the display's %.1f ms: "
		          "timer paced until they fit\n", load_avg * period * 1000.0,
		          period * 1000.0);
	} else if (overloaded && (!vsync_lock || load_avg < 0.85)) {
		overloaded = FALSE;
		LOG_PRINT("BMCoco: frames fit the display again (%.1f ms), synchronised to it\n",
		          load_avg * period * 1000.0);
	}

	/* Every 30 seconds in the log: how busy the Pi is, and how long it
	   waited for hard disk and DriveWire images. */
	if (stats_start == 0.0)
		stats_start = now;
	if (now - stats_start >= 30.0 && stats_frames > 0) {
		LOG_PRINT("BMCoco: load %.0f%% of a frame on average, %.0f%% at most, "
		          "%u of %u frames late%s\n", stats_sum * 100.0 / stats_frames,
		          stats_max * 100.0, stats_late, stats_frames,
		          overloaded ? " (timer paced)" : "");
		imgfile_report();
		stats_start = now;
		stats_sum = stats_max = 0.0;
		stats_frames = stats_late = 0;
	}
}

/* ---- Disk activity ------------------------------------------------------- */

/* While a floppy disk is read or written: its drive, track, side and
   sector at the bottom left of the picture, by a red light like a real
   drive's, and whether it is being read, written or the head moved (seek),
   so that a program stuck loading can be seen to be (the wrong disk, say).
   An empty drive, a sector that isn't there or a bad one is shown in red
   for a few seconds. The disk controller (the WD279x of an RS-DOS,
   DragonDOS or Delta cartridge, also in a Multi-Pak) tells the user
   interface each time it starts or stops reading, writing or seeking
   (XRoar's ui_tag_fdc_status), so even the shortest read lights it; its
   registers are also looked at once a frame. The hard disks and
   DriveWire are shown in the same place (activity.c), whichever of them
   was busy last. The disk_activity option (Disk Drives, Show Disk
   Activity) turns it off. */

static int da_enabled = 1;
static struct vdrive_info da_drive;   /* from XRoar's drive */
static struct WD279X *da_fdc;
static DELEGATE_T1(void, bool) da_intrq;  /* the cartridge's own */
static unsigned da_commands;          /* commands finished */
static unsigned da_commands_seen;
static uint8_t da_track, da_sector;
static double da_lit_until, da_shown_until, da_error_until;
static double da_last;                /* when the floppy was last busy */
static const char *da_error;
static const char *da_doing;          /* "read", "write", "seek" or NULL */
/* Where the error was, and what was being done there: shown with it. */
static const char *da_error_doing;
static struct vdrive_info da_error_drive;
static unsigned da_error_sector;

static void da_drive_info(void *sptr, int tag, void *smsg)
{
	struct ui_state_message *msg = smsg;
	(void) sptr;
	(void) tag;
	if (msg->data != NULL)
		da_drive = *(const struct vdrive_info *) msg->data;
}

/* The controller started or stopped reading, writing or seeking. */
static void da_fdc_status(void *sptr, int tag, void *smsg)
{
	struct ui_state_message *msg = smsg;
	const struct wd279x_status *st = msg->data;
	double now;
	(void) sptr;
	(void) tag;
	if (st == NULL || st->active == WD279X_ACTIVITY_IDLE)
		return;
	da_doing = st->active == WD279X_ACTIVITY_READ ? "read"
	           : st->active == WD279X_ACTIVITY_WRITE ? "write" : "seek";
	now = host_time();
	da_lit_until = now + 0.25;
	da_shown_until = now + 2.0;
	da_last = now;
}

static void disk_activity_attach(void)
{
	int client = messenger_client_register();
	da_enabled = host_option_int("disk_activity", 1) != 0;
	activity_set_enabled(da_enabled);
	ui_messenger_join_group(client, ui_tag_disk_drive_info,
	                        MESSENGER_NOTIFY_DELEGATE(da_drive_info, NULL));
	ui_messenger_join_group(client, ui_tag_fdc_status,
	                        MESSENGER_NOTIFY_DELEGATE(da_fdc_status, NULL));
}

/* The controller's interrupt, which it raises when a command is done: in
   between the cartridge's own handler and it, to see how the command went
   (a DOS retries at once, so an error would be gone by the next frame). */
static void da_set_intrq(void *sptr, bool value)
{
	struct WD279X *fdc = sptr;
	if (value) {
		uint8_t st = fdc->status_register;
		const char *error = NULL;
		da_commands++;
		if (st & 0x80)
			error = "no disk";
		else if (st & 0x10)
			error = fdc->status_type1 ? "seek error" : "not found";
		else if ((st & 0x08) && !fdc->status_type1)
			error = "CRC error";
		if (error != NULL) {
			da_error = error;
			da_error_doing = da_doing;
			da_error_drive = da_drive;
			da_error_sector = fdc->sector_register;
			da_error_until = host_time() + 3.0;
		}
	}
	DELEGATE_CALL(da_intrq, value);
}

/* The disk controller plugged in, or in a Multi-Pak slot, if any. */
static struct WD279X *find_fdc(void)
{
	struct cart *c;
	struct part *p;
	unsigned i;
	if (xroar.machine == NULL)
		return NULL;
	c = xroar.machine->get_interface(xroar.machine, "cart");
	if (c == NULL)
		return NULL;
	p = part_component_by_id(&c->part, "FDC");
	for (i = 0; p == NULL && i < 4; i++) {
		char id[6];
		struct part *slot;
		snprintf(id, sizeof id, "slot%u", i);
		slot = part_component_by_id(&c->part, id);
		if (slot != NULL)
			p = part_component_by_id(slot, "FDC");
	}
	return (struct WD279X *) p;
}

/* The floppy's line, if it is shown: its TEXT, whether its light is LIT
   and whether it's an ERROR. */
static int floppy_line(double now, char *text, unsigned size, int *lit, int *error)
{
	struct WD279X *fdc;
	const struct vdrive_info *drive;
	const char *doing;
	unsigned sector;
	int busy, active;
	fdc = find_fdc();
	if (fdc == NULL) {
		da_fdc = NULL;
		return 0;
	}
	if (fdc != da_fdc || fdc->set_intrq.func != da_set_intrq) {
		/* Plugged in (or connected again): nothing has happened yet. */
		da_fdc = fdc;
		da_intrq = fdc->set_intrq;
		fdc->set_intrq = DELEGATE_AS1(void, bool, da_set_intrq, fdc);
		da_commands_seen = da_commands;
		da_track = fdc->track_register;
		da_sector = fdc->sector_register;
		da_doing = NULL;
		return 0;
	}
	busy = (fdc->status_register & 0x01) != 0;
	active = busy || da_commands != da_commands_seen
	         || fdc->track_register != da_track || fdc->sector_register != da_sector;
	da_commands_seen = da_commands;
	da_track = fdc->track_register;
	da_sector = fdc->sector_register;
	if (busy && xroar.vdrive_interface != NULL
	    && vdrive_disk_in_drive(xroar.vdrive_interface, da_drive.drive) == NULL) {
		/* No disk to turn: the controller waits for ever (or until
		   the DOS gives up). */
		da_error = "no disk";
		da_error_doing = da_doing;
		da_error_drive = da_drive;
		da_error_sector = fdc->sector_register;
		da_error_until = now + 3.0;
	}
	if (active) {
		da_lit_until = now + 0.25;
		da_shown_until = now + 2.0;
		da_last = now;
	}
	if (da_error != NULL && now > da_error_until)
		da_error = NULL;
	if (da_error != NULL && da_shown_until < da_error_until) {
		da_shown_until = da_error_until;
		da_last = now;
	}
	if (now > da_shown_until)
		return 0;
	/* An error, while it is shown, with where it was and what failed
	   there (a read, say), rather than what the DOS did next (moving the
	   head back to try again). */
	if (da_error != NULL) {
		drive = &da_error_drive;
		sector = da_error_sector;
		doing = da_error_doing;
	} else {
		drive = &da_drive;
		sector = fdc->sector_register;
		doing = da_doing;
	}
	snprintf(text, size, "D%u T%02u H%u S%02u%s%s%s%s", drive->drive, drive->cylinder,
	         drive->head, sector, doing ? " " : "", doing ? doing : "",
	         da_error ? " " : "", da_error ? da_error : "");
	*lit = now <= da_lit_until;
	*error = da_error != NULL;
	return 1;
}

static void draw_disk_activity(void)
{
	double now, last;
	char text[40], other[40];
	int lit = 0, error = 0, other_lit, other_error, shown;
	if (!da_enabled)
		return;
	now = host_time();
	shown = floppy_line(now, text, sizeof text, &lit, &error);
	if (activity_line(now, other, sizeof other, &other_lit, &other_error, &last)
	    && (!shown || last > da_last)) {
		memcpy(text, other, sizeof text);
		lit = other_lit;
		error = other_error;
		shown = 1;
	}
	if (shown) {
		int w, h;
		shown_size(&w, &h);
		osd_draw_disk_status(fb_pixels, fb_pitch_px, w, h, text, lit, error);
	}
}

static void bm_draw(void *sptr)
{
	double now;
	(void) sptr;
	if (osd_view)
		return;
	track_machine_rate();
	/* Before anything is drawn over the picture. */
	bmcoco_capture_frame(bm_vo);
	turn_picture();
	draw_disk_activity();
	{
		int w, h;
		shown_size(&w, &h);
		osd_draw_notification(fb_pixels, fb_pitch_px, w, h);
	}
	now = host_time();
	if (turbo) {
		/* Show a frame now and then; the rest of the time emulate. */
		if (now - last_present < 0.04) {
			host_yield();
			return;
		}
		host_video_present(FALSE);
		frame_start = 0.0;
	} else {
		measure_load(now);
		host_video_present(display_paces());
		frame_start = host_time();
	}
	last_present = now;
}

static void bm_set_viewport(void *sptr, int w, int h)
{
	(void) sptr;
	if (w < 64)
		w = 64;
	if (w > FB_W)
		w = FB_W;
	if (h < 48)
		h = 48;
	if (h > FB_H)
		h = FB_H;
	vp_w = w;
	vp_h = h;
	vo_render_set_viewport(bm_vo->renderer, vp_w, shown_height());
	bm_vo->renderer->buffer_pitch = fb_pitch_px;
	/* The mouse pointer is in the picture's pixels (process_mouse()):
	   XRoar's mouse joystick (mjoy0) measures it against this. */
	bm_vo->picture_area = (struct vo_picture_area){0, 0, vp_w, shown_height()};
	clear_framebuffer();
	apply_view();
}

static void bm_notify_frame_rate(void *sptr, bool is_60hz)
{
	(void) sptr;
	vp_60hz = is_60hz;
	bm_set_viewport(NULL, vp_w, vp_h);
}

static void bm_vo_free(void *sptr)
{
	struct vo_interface *vo = sptr;
	vo_render_free(vo->renderer);
	free(vo);
}

static struct vo_interface *bm_vo_new(void)
{
	struct vo_interface *vo = vo_interface_new(sizeof(*vo));
	struct vo_render *vr;

	vo_interface_init(vo);
	vr = vo_render_new(VO_RENDER_FMT_RGB565);
	vo_set_renderer(vo, vr);
	vo_render_set_buffer(vr, pic_pixels);
	vr->buffer_pitch = fb_pitch_px;
	vr->notify_frame_rate = DELEGATE_AS1(void, bool, bm_notify_frame_rate, vo);

	vo->free = DELEGATE_AS0(void, bm_vo_free, vo);
	vo->set_viewport = DELEGATE_AS2(void, int, int, bm_set_viewport, vo);
	vo->draw = DELEGATE_AS0(void, bm_draw, vo);
	/* The whole display: XRoar's picture area is the 4:3 part of it. */
	vo_set_draw_area(vo, 0, 0, 640, 480);
	bm_vo = vo;
	bm_set_viewport(NULL, vp_w, vp_h);
	return vo;
}

double bmcoco_refresh_rate(void)
{
	return refresh_rate;
}

double bmcoco_machine_rate(void)
{
	return machine_rate;
}

int bmcoco_vsync_locked(void)
{
	return vsync_lock;
}

void bmcoco_video_settings_changed(void)
{
	da_enabled = host_option_int("disk_activity", 1) != 0;
	activity_set_enabled(da_enabled);
	update_sync_mode();
	apply_view();
}

static void open_sound(void);

/* The display's resolution setting changed (the Pi 5): the mode is set
   again, as after a PAL/NTSC switch (from BMA800XL). */
void bmcoco_display_mode_changed(void)
{
	if (machine_rate > 0.0 && host_display_match_rate(machine_rate))
		measure_refresh_rate();
	update_sync_mode();
	open_sound();
	apply_view();
}

int bmcoco_turbo(void)
{
	return turbo;
}

/* ---- Sound ------------------------------------------------------------------- */

#define AO_RATE 44100
#define AO_FRAGMENT 512

static int16_t ao_fragment[AO_FRAGMENT];
static unsigned ao_rate;          /* 0 if there's no sound */
static unsigned ao_latency;       /* frames */
static int ao_corrections;
static const int16_t silence[1024];

static void open_sound(void)
{
	unsigned ms = (unsigned) host_option_int("audio_buffer_ms", 60);
	/* The Pi 5's HDMI sound plays 32 ms blocks and pads a short one with
	   silence, so it breaks up below 40 ms, and the Pi 4's below 32 ms
	   (BMA800XL 1.4.7). */
#if defined(RASPPI) && RASPPI >= 5
	const unsigned least = 40;
#elif defined(RASPPI) && RASPPI == 4
	const unsigned least = 32;
#else
	const unsigned least = 20;
#endif
	if (ms < least)
		ms = least;
	if (ms > 500)
		ms = 500;
	ao_rate = host_sound_open(AO_RATE, 1, AO_RATE * ms / 1000);
	/* The output may run at another rate (48 kHz HDMI on the Pi 4 and
	   5): XRoar then makes its sound at that rate, and the buffer is
	   counted in its frames. */
	ao_latency = (ao_rate ? ao_rate : AO_RATE) * ms / 1000;
	if (ao_rate == 0)
		LOG_WARN("BMCoco: no sound\n");
}

void bmcoco_sound_settings_changed(void)
{
	open_sound();
}

/* Keeps the sound output fed while the emulation isn't running. */
static void feed_silence(void)
{
	unsigned frames;
	if (ao_rate == 0)
		return;
	frames = host_sound_free_frames();
	/* Keep it about half full, ready for when the emulation goes on. */
	if (frames > ao_latency / 2) {
		frames -= ao_latency / 2;
		while (frames > 0) {
			unsigned n = frames > 1024 ? 1024 : frames;
			host_sound_write(silence, n);
			frames -= n;
		}
	}
}

/* N samples resampled to WANT (linear interpolation, in 16.16 fixed
   point) into OUT. */
static void resample(const int16_t *in, unsigned n, int16_t *out, unsigned want)
{
	unsigned i;
	for (i = 0; i < want; i++) {
		uint32_t pos = want > 1 ? (uint32_t) (((uint64_t) i * (n - 1) << 16) / (want - 1)) : 0;
		unsigned j = pos >> 16;
		int frac = (int) (pos & 0xffff);
		int a = in[j];
		int b = j + 1 < n ? in[j + 1] : a;
		out[i] = (int16_t) (a + (((b - a) * frac) >> 16));
	}
}

/* A fragment from XRoar. The emulation runs at the display's pace or a
   timer's, never quite the sound output's, so the buffer is kept about half
   full: each fragment is squeezed or stretched a little, the more the
   further the buffer is from half full, up to 2%. That covers all the
   frame lock allows (it locks within 2%: a CoCo 3's 59.69 Hz on a 60 Hz
   display is 0.5% fast, a PAL CoCo's 50.32 Hz on 50 Hz 0.6%), far too
   little to hear; dropping whole samples instead, or what doesn't fit,
   clicks. */
static void play_fragment(const int16_t *samples, unsigned n)
{
	static int16_t buf[AO_FRAGMENT * 2 + 1];
	static double carry;   /* the fraction of a sample left over */
	unsigned free_frames, used, want;
	if (ao_rate == 0)
		return;
	free_frames = host_sound_free_frames();
	used = free_frames < ao_latency ? ao_latency - free_frames : 0;

	if (turbo) {
		/* Far too much sound: play what fits. */
		if (n > free_frames)
			n = free_frames;
		if (n > 0)
			host_sound_write(samples, n);
		return;
	}
	if (n < 2 || n > AO_FRAGMENT)
		return;
	if (used < ao_latency / 4) {
		/* Running dry: the emptier it is (the emulation slower than
		   real time: a Pi too slow for it), the fragment stretched to up
		   to twice its length, lower in pitch, rather than gaps. */
		unsigned quarter = ao_latency / 4;
		want = n + 1 + n * (quarter - used) / quarter;
		if (want > AO_FRAGMENT * 2 + 1)
			want = AO_FRAGMENT * 2 + 1;
		carry = 0.0;
	} else {
		double half = ao_latency / 2.0;
		double error = (half - used) / half;   /* 1 empty, -1 full */
		double exact;
		if (error > 1.0)
			error = 1.0;
		if (error < -1.0)
			error = -1.0;
		exact = n * (1.0 + 0.02 * error) + carry;
		want = (unsigned) exact;
		carry = exact - want;
	}
	if (want != n) {
		resample(samples, n, buf, want);
		ao_corrections += (int) want - (int) n;
		samples = buf;
		n = want;
	}
	if (n > free_frames) {
		/* No room at all (the emulation got far ahead): drop it. */
		n = free_frames;
	}
	if (n > 0)
		host_sound_write(samples, n);
}

static void *ao_write_buffer(void *sptr, void *buffer)
{
	(void) sptr;
	if (buffer != NULL)
		play_fragment(buffer, AO_FRAGMENT);
	return ao_fragment;
}

static void *ao_write_silence(void *sptr, void *buffer)
{
	(void) sptr;
	feed_silence();
	return buffer;
}

static void ao_free(void *sptr)
{
	struct ao_interface *ao = sptr;
	sound_interface_free(ao->sound_interface);
	free(ao);
}

static void *ao_new(void *cfg)
{
	struct ao_interface *ao = xmalloc(sizeof(*ao));
	(void) cfg;
	*ao = (struct ao_interface){0};
	ao->free = DELEGATE_AS0(void, ao_free, ao);
	ao->sound_interface = sound_interface_new(NULL, SOUND_FMT_S16_HE, ao_rate ? ao_rate : AO_RATE, 1, AO_FRAGMENT);
	if (ao->sound_interface == NULL) {
		free(ao);
		return NULL;
	}
	ao->sound_interface->write_buffer = DELEGATE_AS1(voidp, voidp, ao_write_buffer, ao);
	ao->sound_interface->write_silence = DELEGATE_AS1(voidp, voidp, ao_write_silence, ao);
	return ao;
}

static struct module ao_bmcoco_module = {
	.name = "bmcoco", .description = "BMCoco sound (HDMI or headphones)",
	.new = ao_new,
};

static struct module * const bmcoco_ao_module_list[] = {
	&ao_bmcoco_module, NULL
};

/* ---- The user interface module -------------------------------------------- */

extern struct module filereq_null_module;

static struct module * const bmcoco_filereq_module_list[] = {
	&filereq_null_module, NULL
};

static struct joystick_module * const bmcoco_js_module_list[] = {
	&bmcoco_js_mod, NULL
};

static void ui_free(void *sptr)
{
	free(sptr);
}

/* Each machine's settings from the menu, kept in bmcoco.cfg (NAME is the
   machine's, as in xroar.conf):
     ram_NAME=K           its RAM
     bas_NAME=ROM         a CoCo 1 or 2's Color BASIC (bas10 ... bas13)
     extbas_NAME=0 or 1   a CoCo 1 or 2 without or with Extended BASIC
     cart_NAME=CART       its cartridge, or none
   Below 16K a CoCo 1 or 2 has only Color BASIC unless extbas_NAME=1
   (Extended BASIC needs 16K, and Disk BASIC Extended BASIC), as real 4K
   and 8K CoCos did; XRoar on its own loads both, and hangs. They are
   put onto the machines XRoar has set up from xroar.conf before it makes
   one, and again when the menu changes them. What xroar.conf gave is
   kept, to go back to when a setting is taken away. */
struct machine_defaults {
	struct machine_config *mc;
	bool bas_dfn, extbas_dfn, default_cart_dfn, cart_enabled;
	char *bas_rom, *extbas_rom, *default_cart;
};
#define MAX_MACHINE_DEFAULTS 64
static struct machine_defaults machine_defaults[MAX_MACHINE_DEFAULTS];

static struct machine_defaults *defaults_of(struct machine_config *mc)
{
	int i;
	for (i = 0; i < MAX_MACHINE_DEFAULTS; i++) {
		struct machine_defaults *d = &machine_defaults[i];
		if (d->mc == mc)
			return d;
		if (d->mc == NULL) {
			d->mc = mc;
			d->bas_dfn = mc->bas_dfn;
			d->extbas_dfn = mc->extbas_dfn;
			d->default_cart_dfn = mc->default_cart_dfn;
			d->cart_enabled = mc->cart_enabled;
			d->bas_rom = mc->bas_rom ? xstrdup(mc->bas_rom) : NULL;
			d->extbas_rom = mc->extbas_rom ? xstrdup(mc->extbas_rom) : NULL;
			d->default_cart = mc->default_cart ? xstrdup(mc->default_cart) : NULL;
			return d;
		}
	}
	return NULL;
}

static void set_string(char **p, const char *value)
{
	free(*p);
	*p = value ? xstrdup(value) : NULL;
}

static int is_coco12(const struct machine_config *mc)
{
	return mc->architecture != NULL && strcmp(mc->architecture, "coco") == 0;
}

/* Color BASIC 1.3 doesn't start in 4K or 8K: below 16K, unless one is
   chosen, the newest of 1.2, 1.1 and 1.0 there is (1.3 if there's no
   other). */
static const char *small_coco_basic(void)
{
	static const char *const names[] = {"bas12", "bas11", "bas10", NULL};
	int i;
	for (i = 0; names[i] != NULL; i++) {
		sds path = romlist_find(names[i]);
		if (path != NULL) {
			sdsfree(path);
			return names[i];
		}
	}
	return "";
}

int bmcoco_machine_extbas(struct machine_config *mc)
{
	char key[64];
	snprintf(key, sizeof key, "extbas_%s", mc->name);
	if (!is_coco12(mc))
		return TRUE;
	return host_option_int(key, mc->ram >= 16 ? 1 : 0) != 0;
}

void bmcoco_apply_machine_settings(struct machine_config *mc)
{
	struct machine_defaults *d = defaults_of(mc);
	const char *value;
	char key[64];
	int k;
	if (d == NULL)
		return;
	snprintf(key, sizeof key, "ram_%s", mc->name);
	k = host_option_int(key, 0);
	if (k > 0 && k != mc->ram) {
		mc->ram = k;
		if (mc->architecture == NULL || strcmp(mc->architecture, "coco3") != 0)
			mc->ram_org = ANY_AUTO;
	}
	if (is_coco12(mc)) {
		snprintf(key, sizeof key, "bas_%s", mc->name);
		value = host_option(key, "");
		if (value[0] == '\0' && mc->ram < 16 && !d->bas_dfn)
			value = small_coco_basic();
		if (value[0] != '\0') {
			set_string(&mc->bas_rom, value);
			mc->bas_dfn = 1;
		} else {
			set_string(&mc->bas_rom, d->bas_rom);
			mc->bas_dfn = d->bas_dfn;
		}
		if (bmcoco_machine_extbas(mc)) {
			set_string(&mc->extbas_rom, d->extbas_rom);
			mc->extbas_dfn = d->extbas_dfn;
		} else {
			set_string(&mc->extbas_rom, NULL);
			mc->extbas_dfn = 1;
		}
	}
	snprintf(key, sizeof key, "cart_%s", mc->name);
	value = host_option(key, "");
	if (strcmp(value, "none") == 0) {
		mc->cart_enabled = 0;
	} else if (value[0] != '\0' && cart_config_by_name(value) != NULL) {
		set_string(&mc->default_cart, value);
		mc->default_cart_dfn = 1;
		mc->cart_enabled = 1;
	} else {
		set_string(&mc->default_cart, d->default_cart);
		mc->default_cart_dfn = d->default_cart_dfn;
		/* Disk BASIC needs Extended BASIC. */
		mc->cart_enabled = d->cart_enabled && bmcoco_machine_extbas(mc);
	}
}

static void apply_machine_settings(void)
{
	struct slist *l;
	for (l = machine_config_list(); l != NULL; l = l->next)
		bmcoco_apply_machine_settings(l->data);
}

/* The file a ROM name (bas13, @coco...) stands for, without its folder,
   or NULL. */
const char *bmcoco_rom_file(const char *name)
{
	static char buf[4][64];
	static int next;
	sds path;
	const char *base;
	char *out;
	if (name == NULL || name[0] == '\0')
		return NULL;
	path = romlist_find(name);
	if (path == NULL)
		return NULL;
	base = strrchr(path, '/');
	out = buf[next++ & 3];
	snprintf(out, sizeof buf[0], "%s", base ? base + 1 : path);
	sdsfree(path);
	return out;
}

static void *ui_new(void *cfg)
{
	struct ui_interface *ui = xmalloc(sizeof(*ui));
	(void) cfg;
	*ui = (struct ui_interface){0};
	ui->free = DELEGATE_AS0(void, ui_free, ui);
	ui->vo_interface = bm_vo_new();
	/* XRoar's host keyboard tables (each front end sets them up). */
	hk_init();
	bmcoco_menu_attach();
	disk_activity_attach();
	bmcoco_rs232_settings_changed();
	apply_machine_settings();
	return ui;
}

static struct ui_module ui_bmcoco_module = {
	.common = { .name = "bmcoco", .description = "BMCoco", .new = ui_new },
	.filereq_module_list = bmcoco_filereq_module_list,
	.ao_module_list = bmcoco_ao_module_list,
	.joystick_module_list = bmcoco_js_module_list,
};

static struct ui_module * const bmcoco_ui_module_list[] = {
	&ui_bmcoco_module, NULL
};

/* ---- Machines and ROMs ------------------------------------------------------- */

static int machine_works(struct machine_config *mc)
{
	const struct partdb_entry *pe;
	const struct machine_partdb_entry *mpe;
	if (mc == NULL)
		return FALSE;
	pe = partdb_find_entry(mc->architecture);
	if (pe == NULL || !partdb_ent_is_a(pe, "machine"))
		return FALSE;
	mpe = (const struct machine_partdb_entry *) pe;
	return mpe->is_working_config != NULL && mpe->is_working_config(mc);
}

/* Adds "name" to LIST if the ROM isn't found. */
static void check_rom(char *list, size_t size, const char *rom)
{
	sds path;
	if (rom == NULL)
		return;
	path = romlist_find(rom);
	if (path != NULL) {
		sdsfree(path);
		return;
	}
	/* "@coco" is a list of names: the first is the usual one. */
	if (rom[0] == '@') {
		static const struct { const char *list; const char *file; } usual[] = {
			{"@coco", "bas13.rom"}, {"@coco_ext", "extbas11.rom"},
			{"@coco1", "bas10.rom"}, {"@coco1e", "bas11.rom"},
			{"@coco1e_ext", "extbas10.rom"}, {"@coco2", "bas12.rom"},
			{"@coco2_ext", "extbas11.rom"}, {"@coco2b", "bas13.rom"},
			{"@coco3", "coco3.rom"}, {"@coco3p", "coco3p.rom"},
			{"@mc10", "mc10.rom"}, {"@dragon32", "d32.rom"},
			{"@dragon64", "d64_1.rom"}, {"@dragon64_alt", "d64_2.rom"},
			{"@deluxecoco", "deluxe.rom"},
			{"@cp400", "cp400bas.rom"}, {"@cp400ext", "cp400extbas.rom"},
			{"@mx1600", "mx1600bas.rom"}, {"@mx1600ext", "mx1600extbas.rom"},
		};
		unsigned i;
		for (i = 0; i < sizeof(usual) / sizeof(usual[0]); i++) {
			if (strcmp(rom, usual[i].list) == 0) {
				rom = usual[i].file;
				break;
			}
		}
	}
	if (strstr(list, rom) != NULL)
		return;
	if (list[0] != '\0')
		strncat(list, ", ", size - strlen(list) - 1);
	strncat(list, rom[0] == '@' ? rom + 1 : rom, size - strlen(list) - 1);
}

const char *bmcoco_machine_description(void)
{
	struct machine_config *mc = xroar.machine_config;
	if (mc == NULL)
		return "";
	return mc->description ? mc->description : mc->name;
}

const char *bmcoco_missing_roms(void)
{
	static char missing[128];
	struct machine_config *mc = xroar.machine_config;
	missing[0] = '\0';
	if (mc == NULL || machine_works(mc))
		return NULL;
	check_rom(missing, sizeof(missing), mc->bas_rom);
	check_rom(missing, sizeof(missing), mc->extbas_rom);
	check_rom(missing, sizeof(missing), mc->altbas_rom);
	return missing[0] != '\0' ? missing : "the machine's ROMs";
}

/* The cartridge given for the hard disks (hd_cart, with hd0 or hd1, as
   build_args() passes them) back in after a machine change, which brings
   the new machine's own (RS-DOS on a CoCo 2). XRoar gives it the images
   again as it plugs it in. */
static void restore_hd_cart(void)
{
	struct cart_config *cc;
	struct cart *c;
	const char *name = host_option("hd_cart", "");
	if (name[0] == '\0' || (host_option("hd0", "")[0] == '\0'
	                         && host_option("hd1", "")[0] == '\0'))
		return;
	cc = cart_config_by_name(name);
	if (cc == NULL || xroar.machine == NULL)
		return;
	c = xroar.machine->get_interface(xroar.machine, "cart");
	if (c != NULL && c->config == cc)
		return;
	ui_update_state(-1, ui_tag_cartridge, cc->id, NULL);
	xroar_hard_reset();
}

/* Without machine= in cmdline.txt, start the first CoCo there are ROMs for
   (XRoar on its own would prefer a Dragon). */
static void choose_machine(void)
{
	static const char *const preferred[] = {
		"coco2bus", "cocous", "coco3", "coco2b", "coco", "coco3p",
		"deluxecoco", "mc10", "dragon64", "dragon32", NULL
	};
	int i;
	if (host_option("machine", NULL) != NULL)
		return;
	for (i = 0; preferred[i] != NULL; i++) {
		struct machine_config *mc = machine_config_by_name(preferred[i]);
		if (mc != NULL && machine_works(mc)) {
			if (mc != xroar.machine_config) {
				ui_update_state(-1, ui_tag_machine, mc->id, NULL);
				restore_hd_cart();
			}
			return;
		}
	}
	/* None: stay with a CoCo 2, which tells what it's missing. */
	{
		struct machine_config *mc = machine_config_by_name("coco2bus");
		if (mc != NULL && mc != xroar.machine_config) {
			ui_update_state(-1, ui_tag_machine, mc->id, NULL);
			restore_hd_cart();
		}
	}
}

/* ---- Files ---------------------------------------------------------------- */

/* XRoar writes disk images back only when they're ejected, and the SD
   card's file system caches what it can. Since the Pi can be switched off
   at any time, write changed disks once the drives have been left alone for
   two seconds, or ten seconds after the change if they stay busy (the CoCo
   waits while a whole image is written), and push everything out to the
   card. */
#define DISK_SAVE_IDLE  2.0
#define DISK_SAVE_LATEST 10.0
static double disk_dirty_since;

/* XRoar reads and writes the images a sector at a time, and the C library's
   own buffer is 512 bytes: an SD card takes 2 to 3 ms for each write, and
   little more for many sectors at once. vdisk.c opens them here
   (vdisk_fopen.h). Without the memory for it, the buffer stays small. */
#define DISK_FILE_BUFFER (64 * 1024)

FILE *bmcoco_disk_fopen(const char *path, const char *mode)
{
	FILE *f = fopen(path, mode);
	if (f != NULL)
		setvbuf(f, NULL, _IOFBF, DISK_FILE_BUFFER);
	return f;
}

static int disks_dirty(void)
{
	unsigned drive;
	if (xroar.vdrive_interface == NULL)
		return FALSE;
	for (drive = 0; drive < 4; drive++) {
		struct vdisk *disk = vdrive_disk_in_drive(xroar.vdrive_interface, drive);
		if (disk != NULL && disk->dirty && disk->write_back)
			return TRUE;
	}
	return FALSE;
}

static void sync_files(int force)
{
	int fd;
	if (disks_dirty()) {
		double now = host_time();
		if (disk_dirty_since == 0.0)
			disk_dirty_since = now;
		if (force || now - disk_dirty_since >= DISK_SAVE_LATEST
		    || (now - disk_dirty_since >= DISK_SAVE_IDLE
		        && now - da_last >= DISK_SAVE_IDLE)) {
			vdrive_flush(xroar.vdrive_interface);
			disk_dirty_since = 0.0;
			LOG_PRINT("Floppy disks: changes written in %d ms\n",
			          (int) ((host_time() - now) * 1000.0 + 0.5));
		}
	} else {
		disk_dirty_since = 0.0;
	}
	imgfile_flush();
	imgfile_expire();
	fflush(NULL);
	for (fd = 3; fd < 20; fd++)
		fsync(fd);
}

/* ---- Requests from the web UI ------------------------------------------ */

/* The web UI's server runs as a Circle task, which only runs when the
   emulator yields, so these are only ever set between emulation steps. */
static volatile int request_power = -1;   /* 0 reboot, 1 power off */
static volatile int request_coldstart = FALSE;
static volatile int request_autostart = FALSE;
static char autostart_path[512];

void bmcoco_request_power(int power_off)
{
	request_power = power_off ? 1 : 0;
}

/* Called by the web UI. */
void bmcoco_request_coldstart(void)
{
	request_coldstart = TRUE;
}

/* Name kept from BMC64, whose web UI code calls it. */
void emu_autostart_interrupt(const char *path)
{
	snprintf(autostart_path, sizeof(autostart_path), "%s", path);
	request_autostart = TRUE;
}

int bmcoco_pending_requests(void)
{
	return request_power >= 0 || request_coldstart || request_autostart
	       || bmcoco_web_capture_waiting();
}

static void handle_requests(void)
{
	bmcoco_web_requests();
	if (request_autostart) {
		request_autostart = FALSE;
		LOG_PRINT("Web UI: starting %s\n", autostart_path);
		xroar_load_file_by_type(autostart_path, 1);
	}
	if (request_coldstart) {
		request_coldstart = FALSE;
		LOG_PRINT("Web UI: hard reset\n");
		xroar_hard_reset();
	}
	if (request_power >= 0) {
		int power_off = request_power;
		request_power = -1;
		LOG_PRINT("%s\n", power_off ? "Shutting down" : "Rebooting");
		/* Ejecting writes back changed disks. */
		if (xroar.vdrive_interface != NULL) {
			unsigned drive;
			for (drive = 0; drive < 4; drive++)
				vdrive_eject_disk(xroar.vdrive_interface, drive);
		}
		sync_files(TRUE);
		/* Tell the servers (DriveWire, the modem's BBS, NitrOS-9's
		   channels) the connections are over; a reboot alone would
		   leave them waiting. */
		host_tcp_close_all();
		if (power_off)
			host_power_off();
		else
			host_reboot();
	}
}

/* ---- Menus waiting -------------------------------------------------------- */

static double last_sync_time;

void bmcoco_idle(void)
{
	double now = host_time();
	feed_silence();
	imgfile_tick();
	if (now - last_sync_time >= 1.0) {
		last_sync_time = now;
		sync_files(FALSE);
		bmcoco_check_usb_sticks();
	}
	/* Media requests are done without closing the menus. */
	bmcoco_web_requests();
	if (request_power >= 0)
		handle_requests();
}

/* ---- Timer pacing ----------------------------------------------------------- */

/* Emulated time since the last resync, and the real time it started. */
static double paced_emulated;
static double paced_start;
static event_ticks paced_last_tick;

static void reset_pacing(void)
{
	paced_emulated = 0.0;
	paced_start = host_time();
	paced_last_tick = event_current_tick;
	have_vsync_tick = FALSE;
}

/* After a slice of emulation: wait until real time catches up with it. */
static void pace(void)
{
	double ahead;
	paced_emulated += (double) (event_ticks) (event_current_tick - paced_last_tick)
	                  / (double) EVENT_TICK_RATE;
	paced_last_tick = event_current_tick;
	if (display_paces() || turbo) {
		/* The display does the pacing (or nothing does). */
		paced_emulated = 0.0;
		paced_start = host_time();
		return;
	}
	ahead = paced_emulated - (host_time() - paced_start);
	if (ahead > 0.001) {
		host_sleep_us((unsigned) (ahead * 1000000.0));
		paced_sleep += ahead;
	} else if (ahead < -0.25) {
		/* Fell well behind (loading, a slow moment): don't race to
		   catch up. */
		paced_emulated = 0.0;
		paced_start = host_time();
	}
}

void bmcoco_set_turbo(int on)
{
	turbo = on;
	/* "Rate limit", as XRoar calls it (its Shift+F12). */
	osd_notify(on ? "Rate limit off" : "Rate limit on");
	reset_pacing();
}

/* ---- Input --------------------------------------------------------------- */

static int open_menu;
static int pad_last_menu[HOST_PADS];

/* A USB mouse moves a pointer over the picture, which XRoar's Mouse
   joystick (mjoy0, plugged into a port in the menu's Joysticks page) reads
   as a position, as the CoCo's own mouse and the Hi-Res joystick do. One
   step of the mouse is a pixel across, half a line down (the CoCo's lines
   are drawn twice as tall as its pixels are wide); mouse_speed= (percent)
   in cmdline.txt changes both. */
static double mouse_x = -1.0, mouse_y = -1.0;

static void process_mouse(void)
{
	int dx, dy, buttons;
	double speed;
	if (!host_mouse_read(&dx, &dy, &buttons) || bm_vo == NULL)
		return;
	if (mouse_x < 0.0) {
		mouse_x = vp_w / 2.0;
		mouse_y = shown_height() / 2.0;
	}
	speed = host_option_int("mouse_speed", 100) / 100.0;
	{
		/* The picture turned: the mouse moves across the screen, the
		   pointer across the CoCo's picture. */
		int sx = dx, sy = dy;
		switch (rotation) {
		case 90: dx = sy; dy = -sx; break;
		case 180: dx = -sx; dy = -sy; break;
		case 270: dx = -sy; dy = sx; break;
		default: break;
		}
	}
	mouse_x += dx * speed;
	mouse_y += dy * speed * 0.5;
	if (mouse_x < 0.0)
		mouse_x = 0.0;
	if (mouse_x > vp_w - 1)
		mouse_x = vp_w - 1;
	if (mouse_y < 0.0)
		mouse_y = 0.0;
	if (mouse_y > shown_height() - 1)
		mouse_y = shown_height() - 1;
	bm_vo->mouse.axis[0] = (int) mouse_x;
	bm_vo->mouse.axis[1] = (int) mouse_y;
	/* XRoar numbers the buttons as SDL does, left, middle, right, and
	   gives the CoCo's second button the right one (button[2]). */
	bm_vo->mouse.button[0] = (buttons & 1) != 0;
	bm_vo->mouse.button[1] = (buttons & 4) != 0;
	bm_vo->mouse.button[2] = (buttons & 2) != 0;
}

/* The keypad's digits, '.', '-', '/' and Enter as the main keys' (the
   CoCo has no keypad). XRoar's typed keys mode would pass on their
   symbols, which aren't characters, and nothing would be pressed: Glen
   Hewlett's games take a coin on 5. */
static int main_key(int usage)
{
	if (usage >= 0x59 && usage <= 0x62)
		return usage - 0x59 + 0x1e;     /* 1-9, 0 */
	switch (usage) {
	case 0x54: return 0x38;                 /* / */
	case 0x56: return 0x2d;                 /* - */
	case USAGE_KP_ENTER: return USAGE_RETURN;
	case 0x63: return 0x37;                 /* . */
	default: return usage;
	}
}

static void process_input(void)
{
	int usage, pressed, pad;
	process_mouse();
	while (host_key_event(&usage, &pressed)) {
		/* The power key: Shut Down. The Pi 400's keyboard sends it for
		   Fn+F10 while the Pi is running (Raspberry Pi, "Have you tried
		   turning it off and on again?", raspberrypi.com news, 2021). */
		if (usage == USAGE_POWER) {
			if (pressed)
				bmcoco_request_power(1);
			continue;
		}
		if (usage == KEY_MENU) {
			if (pressed)
				open_menu = TRUE;
			continue;
		}
		if (usage == KEY_TURBO) {
			if (pressed)
				bmcoco_set_turbo(!turbo);
			continue;
		}
		if (usage == KEY_CAPTURE || usage == USAGE_PRINT_SCREEN) {
			if (pressed)
				bmcoco_capture_key();
			continue;
		}
		if (usage == KEY_RESET) {
			if (pressed) {
				if (host_key_modifiers() & 0x22) {
					osd_notify("Hard reset");
					xroar_hard_reset();
				} else {
					osd_notify("Reset");
					xroar_soft_reset();
				}
			}
			continue;
		}
		/* With Ctrl held, XRoar's keyboard code runs emulator commands
		   meant for its desktop versions (Ctrl+Q quits); the CoCo has no
		   Ctrl key (the CoCo 3's is on Caps Lock and the Windows keys). */
		if (usage < 0 || usage > 0xff || usage == USAGE_LCTRL || usage == USAGE_RCTRL)
			continue;
		usage = main_key(usage);
		if (pressed)
			hk_scan_press((uint8_t) usage);
		else
			hk_scan_release((uint8_t) usage);
	}

	/* Gamepad Home, or Select and Start together, open the menu. */
	for (pad = 0; pad < HOST_PADS; pad++) {
		int state = host_pad_state(pad);
		int menu;
		if (state < 0)
			state = 0;
		menu = (state & HOST_PAD_HOME)
		       || ((state & HOST_PAD_SELECT) && (state & HOST_PAD_START));
		if (menu && !pad_last_menu[pad])
			open_menu = TRUE;
		pad_last_menu[pad] = menu;
	}
	bmcoco_pad_keys();
}

/* ---- Main loop --------------------------------------------------------------- */

/* Shows the web UI's address once the network is up. */
static void show_network_address(void)
{
	static int shown;
	char address[32];
	if (shown || !option_on("webui", TRUE))
		return;
	if (host_network_address(address, sizeof(address))) {
		char text[64];
		snprintf(text, sizeof(text), "Web UI: http://%s/", address);
		osd_notify(text);
		shown = TRUE;
	}
}

/* Builds XRoar's command line from cmdline.txt options. */
static int build_args(char **argv, int max)
{
	int argc = 0;
	const char *value;

	argv[argc++] = "xroar";

	value = host_option("machine", NULL);
	if (value != NULL && *value != '\0') {
		argv[argc++] = "-default-machine";
		argv[argc++] = (char *) value;
	}

	/* The Color Computer Archive's CP-400 Extended BASIC is
	   cp400extbas.rom; XRoar looks for cp400ext.rom. */
	argv[argc++] = "-romlist";
	argv[argc++] = "cp400ext=cp400ext,cp400extbas";

	/* Hard disk images chosen in the menu, and the cartridge they were
	   used with (an IDE interface). Copied: argv outlives the lookups. */
	{
		static char hd_cart[64], hd[2][512];
		static const char *const hd_keys[2] = {"hd0", "hd1"};
		static const char *const hd_args[2] = {"-load-hd0", "-load-hd1"};
		int d, any = FALSE;
		snprintf(hd_cart, sizeof hd_cart, "%s", host_option("hd_cart", ""));
		for (d = 0; d < 2; d++) {
			snprintf(hd[d], sizeof hd[d], "%s", host_option(hd_keys[d], ""));
			any |= hd[d][0] != '\0';
		}
		if (hd_cart[0] != '\0' && any) {
			argv[argc++] = "-cart";
			argv[argc++] = hd_cart;
			for (d = 0; d < 2; d++) {
				if (hd[d][0] != '\0') {
					argv[argc++] = (char *) hd_args[d];
					argv[argc++] = hd[d];
				}
			}
		}
	}

	/* The Becker port's DriveWire server (src/port/becker.c). Copied:
	   argv outlives the lookups. */
	{
		static char becker_ip[64], becker_port[16];
		snprintf(becker_ip, sizeof becker_ip, "%s", host_option("becker_ip", ""));
		snprintf(becker_port, sizeof becker_port, "%s", host_option("becker_port", ""));
		if (becker_ip[0] != '\0') {
			argv[argc++] = "-becker-ip";
			argv[argc++] = becker_ip;
		}
		if (becker_port[0] != '\0') {
			argv[argc++] = "-becker-port";
			argv[argc++] = becker_port;
		}
	}

	/* Keyboard layout for "typed characters" mode and the menus. */
	value = host_option("keyboard", "us");
	argv[argc++] = "-kbd-lang";
	argv[argc++] = (char *) value;

	/* Keys type the characters printed on them (Shift+' types "), rather
	   than being the CoCo key in the same place. The menu turns it off
	   for games that want the CoCo's layout. */
	argv[argc++] = option_on("typed_keys", TRUE) ? "-kbd-translate" : "-no-kbd-translate";

	/* Artifact colour renderer: none, simple, 5bit, partial, simulated. */
	value = host_option("artifacts", NULL);
	if (value != NULL && *value != '\0') {
		argv[argc++] = "-ccr";
		argv[argc++] = (char *) value;
	}

	/* Picture area: zoomed, title, action, underscan. */
	value = host_option("picture", NULL);
	if (value != NULL && *value != '\0') {
		argv[argc++] = "-vo-picture";
		argv[argc++] = (char *) value;
	}

	/* cmp (S-Video), cmp-br, cmp-rb (composite: artifact colours) or rgb. */
	value = host_option("tv_input", NULL);
	if (value != NULL && *value != '\0') {
		argv[argc++] = "-tv-input";
		argv[argc++] = (char *) value;
	}

	/* Which joystick is plugged into each port: joy0, joy1, kjoy0. */
	value = host_option("joy_right", NULL);
	if (value != NULL && *value != '\0') {
		argv[argc++] = "-joy-right";
		argv[argc++] = (char *) value;
	}
	value = host_option("joy_left", NULL);
	if (value != NULL && *value != '\0') {
		argv[argc++] = "-joy-left";
		argv[argc++] = (char *) value;
	}

	argv[argc++] = "-volume";
	argv[argc++] = (char *) host_option("volume", "70");

	/* A disk, tape, cartridge or program to start: autostart=/games/x.dsk */
	value = host_option("autostart", NULL);
	if (value != NULL && *value != '\0' && argc + 2 <= max) {
		argv[argc++] = "-run";
		argv[argc++] = (char *) value;
	}

	argv[argc] = NULL;
	return argc;
}

static void fatal(const char *text)
{
	LOG_ERROR("%s\n", text);
	osd_open();
	osd_message(text, FALSE);
	for (;;) {
		bmcoco_idle();
		host_video_present(TRUE);
	}
}

#ifndef BMCOCO_VERSION
#define BMCOCO_VERSION "dev"
#endif

/* How long the start-up screen stays, at least. */
#define SPLASH_SECONDS 1.5

static void show_splash(void)
{
	char version[64];
	snprintf(version, sizeof version, "Version %s", BMCOCO_VERSION);
	osd_splash(version, "Starting the CoCo...");
	host_video_present(TRUE);
}

void bmcoco_main(void)
{
	static char *argv[64];
	int argc, pitch;
	double last_second, splash_until = 0.0;

	/* Square if the picture is to be turned on its side (rotate=90 or
	   270): it is then FB_W high. */
	{
		int r = host_option_int("rotate", 0);
		fb_rows = r == 90 || r == 270 ? FB_W : FB_H;
	}
	if (host_video_init(FB_W, fb_rows, &fb_pixels, &pitch) != 0) {
		LOG_ERROR("BMCoco: no display\n");
		for (;;)
			host_sleep_us(1000000);
	}
	fb_pitch_px = pitch / 2;
	pic_pixels = fb_pixels;
	clear_framebuffer();
	bmcoco_set_rotation(host_option_int("rotate", 0));
	apply_view();
	measure_refresh_rate();
	open_sound();

	/* The start-up screen, kept for a moment (XRoar starts in well under
	   a second); splash=0 leaves it out. */
	if (host_option_int("splash", 1)) {
		show_splash();
		splash_until = host_time() + SPLASH_SECONDS;
	}

	/* The built-in DriveWire server's disks (the menu's DriveWire page). */
	{
		int d;
		for (d = 0; d < DWSERVER_DRIVES; d++) {
			char key[8];
			const char *path;
			snprintf(key, sizeof key, "dw%d", d);
			path = host_option(key, "");
			if (path[0] != '\0' && !dwserver_set_drive(d, path))
				LOG_WARN("DriveWire: can't open %s for drive %d\n", path, d);
		}
	}

	argc = build_args(argv, 62);
	ui_module_list = bmcoco_ui_module_list;
	if (xroar_init(argc, argv) == NULL)
		fatal("XRoar did not start. The log (see the User Guide) says why.");
	xroar_init_finish();
	choose_machine();
	if (splash_until > 0.0) {
		show_splash();   /* again: XRoar cleared the screen as it started */
		while (host_time() < splash_until) {
			bmcoco_idle();
			host_video_present(TRUE);
		}
		bmcoco_osd_view(FALSE);
	}

	{
		const char *missing = bmcoco_missing_roms();
		if (missing != NULL) {
			char text[320];
			snprintf(text, sizeof(text),
			         "ROMs not found: %s\n\n"
			         "Copy the Color Computer ROM files into the roms folder "
			         "on the SD card (see ROMS.txt there), then restart.\n\n"
			         "Press F12 for the menu.", missing);
			LOG_WARN("BMCoco: ROMs not found: %s\n", missing);
			osd_message(text, TRUE);
		}
	}

	reset_pacing();
	last_second = host_time();

	for (;;) {
		double now;

		process_input();
		if (open_menu) {
			open_menu = FALSE;
			hk_focus_in();
			bmcoco_menu();
			/* Keys held when the menu closed must not stick. */
			hk_focus_in();
			reset_pacing();
		}

		xroar_run(EVENT_MS(10));
		cartbus_frame();
		bmcoco_becker_frame();
		bmcoco_rs232_frame();
		bmcoco_hires_frame();
		imgfile_tick();
		pace();

		now = host_time();
		if (now - last_second >= 1.0) {
			last_second = now;
			sync_files(FALSE);
			bmcoco_check_usb_sticks();
			show_network_address();
			if (ao_corrections > 200 || ao_corrections < -200) {
				LOG_DEBUG(1, "BMCoco: sound rate corrections %+d\n", ao_corrections);
			}
			ao_corrections = 0;
		}
		handle_requests();
	}
}
