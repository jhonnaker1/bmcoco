/*
 * web_requests.c - the web UI's media and screen capture requests, done by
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
 * Source: BMA800XL's src/port/webui_requests.c (the media queue and record,
 * and the screen capture's states). The queue of media requests follows
 * BMC64's emu_media_interrupt() (third_party/common/ui.c).
 *
 * Modified for BMCoco: XRoar's disks, cassette, cartridge and hard disks;
 * the reboot, power off, cold start and autostart requests stay in
 * platform.c.
 */

#include "top-config.h"

#include <stdio.h>
#include <string.h>

#include "logging.h"
#include "xroar.h"

#include "bmcoco.h"
#include "web_requests.h"

/* ---- Screen captures ------------------------------------------------------ */

enum {
	CAPTURE_IDLE, CAPTURE_QUEUED, CAPTURE_SAVING, CAPTURE_SAVED,
	CAPTURE_FAILED, CAPTURE_ABANDONED
};
static int web_capture_state;
static char web_capture_name[BMCOCO_CAPTURE_FILENAME_MAX];

static int change_capture_state(int from, int to)
{
	return __atomic_compare_exchange_n(&web_capture_state, &from, to, 0,
	                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

int bmcoco_request_screen_capture(void)
{
	return change_capture_state(CAPTURE_IDLE, CAPTURE_QUEUED);
}

enum bmcoco_capture_result bmcoco_screen_capture_result(
	char name[BMCOCO_CAPTURE_FILENAME_MAX], int timeout)
{
	for (;;) {
		int state = __atomic_load_n(&web_capture_state, __ATOMIC_ACQUIRE);
		if (state == CAPTURE_SAVED || state == CAPTURE_FAILED) {
			if (state == CAPTURE_SAVED)
				strcpy(name, web_capture_name);
			__atomic_store_n(&web_capture_state, CAPTURE_IDLE, __ATOMIC_RELEASE);
			return state == CAPTURE_SAVED ? BMCOCO_CAPTURE_SAVED : BMCOCO_CAPTURE_FAILED;
		}
		if (!timeout)
			return BMCOCO_CAPTURE_PENDING;
		if (state == CAPTURE_IDLE || state == CAPTURE_ABANDONED ||
		    (state == CAPTURE_QUEUED && change_capture_state(state, CAPTURE_IDLE)) ||
		    (state == CAPTURE_SAVING && change_capture_state(state, CAPTURE_ABANDONED)))
			return BMCOCO_CAPTURE_TIMED_OUT;
	}
}

int bmcoco_web_capture_waiting(void)
{
	return __atomic_load_n(&web_capture_state, __ATOMIC_ACQUIRE) == CAPTURE_QUEUED;
}

int bmcoco_web_capture_start(void)
{
	return change_capture_state(CAPTURE_QUEUED, CAPTURE_SAVING);
}

void bmcoco_web_capture_done(int saved, const char *name)
{
	if (saved)
		snprintf(web_capture_name, sizeof(web_capture_name), "%s", name);
	/* Given up by the web UI: ready for the next one. */
	if (!change_capture_state(CAPTURE_SAVING, saved ? CAPTURE_SAVED : CAPTURE_FAILED))
		__atomic_store_n(&web_capture_state, CAPTURE_IDLE, __ATOMIC_RELEASE);
}

/* ---- Media ---------------------------------------------------------------- */

enum {
	MEDIA_DISK_INSERT, MEDIA_DISK_EJECT, MEDIA_CART_EJECT, MEDIA_TAPE_INSERT,
	MEDIA_TAPE_EJECT, MEDIA_HD_INSERT, MEDIA_HD_EJECT
};

struct media_request {
	int what;
	int drive;
	char path[BMCOCO_MEDIA_PATH_MAX];
};

/* A ring of requests with one writer, the web UI (a Circle task), and one
   reader, the emulator. The counters only go up. */
static struct media_request media_queue[BMCOCO_MEDIA_QUEUE];
static unsigned media_queued;
static unsigned media_done;

/* What is in the machine, brought up to date by the emulator when the web
   UI asks, copied out under media_lock by the web UI. Tickets count the
   refreshes asked for and done; they only go up. */
static struct bmcoco_media media_shown;
static int media_lock;
static unsigned media_wanted;
static unsigned media_filled;

static int queue_media(int what, int drive, const char *path)
{
	unsigned queued = __atomic_load_n(&media_queued, __ATOMIC_RELAXED);
	struct media_request *request;

	if (path != NULL && strlen(path) >= sizeof(request->path))
		return FALSE;
	if (queued - __atomic_load_n(&media_done, __ATOMIC_ACQUIRE) >= BMCOCO_MEDIA_QUEUE)
		return FALSE;
	request = &media_queue[queued % BMCOCO_MEDIA_QUEUE];
	request->what = what;
	request->drive = drive;
	snprintf(request->path, sizeof(request->path), "%s", path != NULL ? path : "");
	__atomic_store_n(&media_queued, queued + 1, __ATOMIC_RELEASE);
	return TRUE;
}

int bmcoco_request_disk_insert(int drive, const char *path)
{
	return drive >= 0 && drive < BMCOCO_MEDIA_DRIVES && queue_media(MEDIA_DISK_INSERT, drive, path);
}

int bmcoco_request_disk_eject(int drive)
{
	return drive >= 0 && drive < BMCOCO_MEDIA_DRIVES && queue_media(MEDIA_DISK_EJECT, drive, NULL);
}

int bmcoco_request_cart_eject(void)
{
	return queue_media(MEDIA_CART_EJECT, 0, NULL);
}

int bmcoco_request_tape_insert(const char *path)
{
	return queue_media(MEDIA_TAPE_INSERT, 0, path);
}

int bmcoco_request_tape_eject(void)
{
	return queue_media(MEDIA_TAPE_EJECT, 0, NULL);
}

int bmcoco_request_hard_disk_insert(int unit, const char *path)
{
	return unit >= 0 && unit < BMCOCO_MEDIA_HARD_DISKS && queue_media(MEDIA_HD_INSERT, unit, path);
}

int bmcoco_request_hard_disk_eject(int unit)
{
	return unit >= 0 && unit < BMCOCO_MEDIA_HARD_DISKS && queue_media(MEDIA_HD_EJECT, unit, NULL);
}

static void lock_media(void)
{
	while (__atomic_exchange_n(&media_lock, 1, __ATOMIC_ACQUIRE))
		;
}

static void unlock_media(void)
{
	__atomic_store_n(&media_lock, 0, __ATOMIC_RELEASE);
}

unsigned bmcoco_request_media(void)
{
	return __atomic_add_fetch(&media_wanted, 1, __ATOMIC_ACQ_REL);
}

int bmcoco_media_get(unsigned ticket, struct bmcoco_media *media)
{
	int filled = (int) (__atomic_load_n(&media_filled, __ATOMIC_ACQUIRE) - ticket) >= 0;
	lock_media();
	*media = media_shown;
	unlock_media();
	return filled;
}

/* A copy is made off to the side, and the lock only held to put it in. */
static void update_media(void)
{
	static struct bmcoco_media now;
	bmcoco_media_read(&now);
	if (memcmp(&now, &media_shown, sizeof(now)) != 0) {
		lock_media();
		media_shown = now;
		unlock_media();
	}
}

static void do_media_request(const struct media_request *request)
{
	int drive = request->drive;
	const char *error;

	switch (request->what) {
	case MEDIA_DISK_INSERT:
		LOG_PRINT("Web UI: drive %d: %s\n", drive, request->path);
		xroar_insert_disk_file(drive, request->path);
		break;
	case MEDIA_DISK_EJECT:
		LOG_PRINT("Web UI: drive %d: ejected\n", drive);
		xroar_eject_disk(drive);
		break;
	case MEDIA_CART_EJECT:
		LOG_PRINT("Web UI: cartridge unplugged\n");
		bmcoco_unplug_cart();
		break;
	case MEDIA_TAPE_INSERT:
		LOG_PRINT("Web UI: cassette %s\n", request->path);
		xroar_insert_input_tape_file(request->path);
		break;
	case MEDIA_TAPE_EJECT:
		LOG_PRINT("Web UI: cassette ejected\n");
		xroar_eject_input_tape();
		break;
	case MEDIA_HD_INSERT:
		LOG_PRINT("Web UI: hard disk %d: %s\n", drive, request->path);
		error = bmcoco_insert_hd(drive, request->path);
		if (error != NULL)
			LOG_PRINT("Web UI: %s\n", error);
		break;
	case MEDIA_HD_EJECT:
		LOG_PRINT("Web UI: hard disk %d: ejected\n", drive);
		bmcoco_eject_hd(drive);
		break;
	}
}

void bmcoco_web_requests(void)
{
	unsigned done = media_done;
	unsigned wanted;

	while (done != __atomic_load_n(&media_queued, __ATOMIC_ACQUIRE)) {
		do_media_request(&media_queue[done % BMCOCO_MEDIA_QUEUE]);
		__atomic_store_n(&media_done, ++done, __ATOMIC_RELEASE);
	}
	wanted = __atomic_load_n(&media_wanted, __ATOMIC_ACQUIRE);
	if (wanted != media_filled) {
		update_media();
		__atomic_store_n(&media_filled, wanted, __ATOMIC_RELEASE);
	}
}
