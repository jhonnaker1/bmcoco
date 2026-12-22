/*
 * web_requests.h - the web UI's media and screen capture requests, done by
 * the emulator between frames.
 *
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
 * Sources: BMA800XL's src/port/media_request.h and
 * src/port/screen_capture_request.h. The queue of media requests follows
 * BMC64's emu_media_interrupt() (third_party/common/ui.c).
 *
 * Modified for BMCoco: the CoCo's drives 0 to 3, cassette, cartridge and
 * hard disks 0 and 1, in one header.
 */

#ifndef BMCOCO_WEB_REQUESTS_H
#define BMCOCO_WEB_REQUESTS_H

#include "screen_capture_name.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BMCOCO_MEDIA_DRIVES 4
#define BMCOCO_MEDIA_HARD_DISKS 2
#define BMCOCO_MEDIA_PATH_MAX 256
/* Requests that can wait at once. */
#define BMCOCO_MEDIA_QUEUE 4

/* What is in the machine. Paths are as XRoar has them; "" when nothing is
   in. Large: keep it out of a task's stack. */
struct bmcoco_media {
	char drive[BMCOCO_MEDIA_DRIVES][BMCOCO_MEDIA_PATH_MAX];
	/* The cartridge plugged in, as XRoar describes it, and the ROM file
	   it was loaded from ("" for one built in). */
	char cart[64];
	char cart_file[BMCOCO_MEDIA_PATH_MAX];
	char cassette[BMCOCO_MEDIA_PATH_MAX];
	char hard_disk[BMCOCO_MEDIA_HARD_DISKS][BMCOCO_MEDIA_PATH_MAX];
	/* The cartridge with the hard disks, or "" if none is plugged in. */
	char hard_disk_interface[64];
};

/* Asks the emulator to bring the record of what is in the machine up to
   date, at the end of its current frame or at once while a menu is open.
   Returns a ticket for bmcoco_media_get(). Several callers may ask at
   once. */
unsigned bmcoco_request_media(void);

/* Copies the record. Returns TRUE if it was brought up to date after
   TICKET was asked for, FALSE if that hasn't happened yet: the caller
   waits and tries again, or after a timeout uses the older copy. */
int bmcoco_media_get(unsigned ticket, struct bmcoco_media *media);

/* Each queues a request and returns FALSE if BMCOCO_MEDIA_QUEUE are
   already waiting. They are done in the order sent, also while a menu is
   open, without closing it. DRIVE is 0 to 3, UNIT 0 or 1. Whether a file
   could be used is only seen in bmcoco_media_get() afterwards, and in the
   log. */
int bmcoco_request_disk_insert(int drive, const char *path);
int bmcoco_request_disk_eject(int drive);
/* Unplugs the cartridge, as the menu's Cartridge > None: kept for the next
   boot, and the machine restarts. */
int bmcoco_request_cart_eject(void);
int bmcoco_request_tape_insert(const char *path);
int bmcoco_request_tape_eject(void);
/* As the menu's Hard Disks page: an IDE interface is plugged in first if
   no cartridge with hard disks is (the machine restarts). Kept for the
   next boot. */
int bmcoco_request_hard_disk_insert(int unit, const char *path);
int bmcoco_request_hard_disk_eject(int unit);

#define BMCOCO_CAPTURE_FILENAME_MAX \
	(BMCOCO_CAPTURE_NUMBER_WIDTH + 1 + BMCOCO_CAPTURE_LABEL_MAX + 4)

enum bmcoco_capture_result {
	BMCOCO_CAPTURE_PENDING, BMCOCO_CAPTURE_SAVED, BMCOCO_CAPTURE_FAILED,
	BMCOCO_CAPTURE_TIMED_OUT
};

/* A screen capture of the next frame. FALSE if one is already waiting.
   Only the caller that queued it may collect its result. */
int bmcoco_request_screen_capture(void);
/* The result, and the file's name in /screencaptures when saved. With
   TIMEOUT, a capture not yet done is given up. */
enum bmcoco_capture_result bmcoco_screen_capture_result(
	char name[BMCOCO_CAPTURE_FILENAME_MAX], int timeout);

/* For the emulator. */

/* Does the waiting media requests, and brings the record up to date if
   asked: after each frame, and while a menu waits for a key. */
void bmcoco_web_requests(void);
/* TRUE if a screen capture is waiting: menus close for it. */
int bmcoco_web_capture_waiting(void);
/* Takes the waiting capture, if there is one (TRUE), and gives its result
   afterwards. */
int bmcoco_web_capture_start(void);
void bmcoco_web_capture_done(int saved, const char *name);

#ifdef __cplusplus
}
#endif

#endif
