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
 * A script on standard input drives the test, one command per line:
 *
 * host_sim.c - runs the BMCoco emulator port on a PC for testing.
 *
 * Implements src/host.h with a simulated display, sound output and input,
 * so XRoar and the port in src/port/ can be tested without a Raspberry Pi.
 * Time is virtual: each display refresh advances the clock by one frame of
 * a 60 Hz (or BMCOCO_REFRESH Hz) display, so tests run as fast as the PC
 * allows.
 *
 *   <frame> key <usage> <0|1>     press or release a key (USB HID usage)
 *   <frame> type <text>            type text (US layout, one key per frame)
 *   <frame> pad <n> <bits>         set gamepad n to HOST_PAD_* bits
 *   <frame> axis <n> <x> <y>       gamepad n's analog stick (0-65535, -1 none)
 *   <frame> gpio <port> <bits>     GPIO joystick port to HOST_JOY_* bits
 *   <frame> usb <1-3> <0|1>        pull out or plug in USB stick 1-3 (usb/,
 *                                  usb2/, usb3/)
 *   <frame> mouse <dx> <dy> <buttons>  the mouse moves (buttons: bit 0 left)
 *   <frame> shot <file.ppm>        save the visible screen
 *   <frame> audio                  print audio statistics
 *   <frame> webui <reboot|coldstart>  a request from the web UI
 *   <frame> webui capture          a screen capture; its result is printed
 *   <frame> webui media            print what is in the machine
 *   <frame> webui disk|hd <n> <path>, tape <path>  insert an image
 *   <frame> webui eject disk|hd <n>, eject tape, eject cart
 *   <frame> run <path>             the web UI starts a file
 *   <frame> peek <mark> <count>    print COUNT bytes of the CoCo's RAM after
 *                                  the 4 characters MARK
 *   <frame> quit                   end the test
 *
 * BMCOCO_SIM_FRAME_MS=N makes each frame's emulation take N ms of the
 * virtual time, as on a computer too slow for it (a Pi 3 with the most
 * accurate artifact colours, say).
 *
 * BMCOCO_SIM_WAV=FILE writes the sound output to FILE (16-bit WAV).
 *
 * BMCOCO_SIM_CPU=1 prints the PC's CPU time a frame, every 60 frames: how
 * hard each screen is to emulate.
 *
 * BMCOCO_SIM_CONNECT_FRAMES=N makes background work (connecting to a
 * DriveWire server) start N frames late, as connecting does on the Pi
 * when the server is slow to answer.
 *
 * With BMCOCO_LIVE=PORT it runs in real time instead, with no script: the
 * screen, keyboard, gamepads and sound are in a web page at
 * http://127.0.0.1:PORT/ (live.c, live.html). tools/hostsim/live.sh starts it.
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <errno.h>
#include <netdb.h>
#include <sys/socket.h>

#include "../../src/host.h"
#include "top-config.h"
#include "machine.h"
#include "part.h"
#include "ram.h"
#include "xroar.h"
#include "live.h"
#include "../../src/port/web_requests.h"

/* Sends made, and their bytes: each would be a packet of its own on the
   Pi (Circle sends each one as a TCP segment). */
static long tcp_sends, tcp_bytes;

/* From src/port/platform.c, called by the web UI on the Pi. */
void bmcoco_request_power(int power_off);
void bmcoco_request_coldstart(void);
void emu_autostart_interrupt(const char *path);

/* ---- Options ---------------------------------------------------------------- */

static const char *option(const char *name)
{
	static char buf[1024];
	const char *cmdline = getenv("BMCOCO_CMDLINE");
	char *p, *save = NULL;
	size_t n = strlen(name);
	if (cmdline == NULL)
		return NULL;
	strncpy(buf, cmdline, sizeof(buf) - 1);
	for (p = strtok_r(buf, " ", &save); p; p = strtok_r(NULL, " ", &save)) {
		if (strncmp(p, name, n) == 0 && p[n] == '=')
			return p + n + 1;
	}
	return NULL;
}

/* Settings changed by the menu, which win over BMCOCO_CMDLINE, as
   bmcoco.cfg does on the Pi. Saved to ./bmcoco.cfg. */
static char set_name[48][24], set_value[48][72];
static int n_set;

int host_option_set(const char *name, const char *value)
{
	int i;
	for (i = 0; i < n_set; i++)
		if (strcmp(set_name[i], name) == 0)
			break;
	if (i == n_set) {
		if (n_set == 48)
			return 0;
		snprintf(set_name[n_set++], sizeof(set_name[0]), "%s", name);
	}
	snprintf(set_value[i], sizeof(set_value[0]), "%s", value);
	return 1;
}

int host_options_save(void)
{
	FILE *f = fopen("bmcoco.cfg", "w");
	int i;
	if (f == NULL)
		return 0;
	for (i = 0; i < n_set; i++)
		fprintf(f, "%s=%s\n", set_name[i], set_value[i]);
	return fclose(f) == 0;
}

/* ./bmcoco.cfg from an earlier run, as the Pi reads it at boot. */
static void load_settings(void)
{
	char line[160];
	FILE *f = fopen("bmcoco.cfg", "r");
	if (f == NULL)
		return;
	while (fgets(line, sizeof(line), f) != NULL) {
		char *eq = strchr(line, '=');
		line[strcspn(line, "\r\n")] = '\0';
		if (eq != NULL && line[0] != '#') {
			*eq = '\0';
			host_option_set(line, eq + 1);
		}
	}
	fclose(f);
}

const char *host_option(const char *name, const char *default_value)
{
	const char *v = option(name);
	int i;
	for (i = 0; i < n_set; i++)
		if (strcmp(set_name[i], name) == 0)
			v = set_value[i];
	static char ret[8][256];
	static int slot;
	/* No start-up screen unless BMCOCO_CMDLINE asks for one (splash=1):
	   the tests count frames from the start. */
	if (v == NULL && strcmp(name, "splash") == 0)
		return "0";
	if (v == NULL)
		return default_value;
	slot = (slot + 1) % 8;
	strncpy(ret[slot], v, 255);
	return ret[slot];
}

int host_option_int(const char *name, int default_value)
{
	const char *v = host_option(name, NULL);
	return v ? atoi(v) : default_value;
}

double host_option_double(const char *name, double default_value)
{
	const char *v = host_option(name, NULL);
	return v ? atof(v) : default_value;
}

/* ---- Time ----------------------------------------------------------------- */

static double now = 0.0;
static double refresh = 60.0;
static double refresh_later = 0.0;  /* refresh rate after start up */
static double frame_work = 0.0;     /* seconds each frame's emulation takes */
static volatile long frame = 0;
static long connect_frames = 0;
static long presents = 0;

static void tick(void);

/* Live mode: the clock is real. */
static int live;

static double real_time(void)
{
	static double start = -1.0;
	struct timespec ts;
	double t;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	t = ts.tv_sec + ts.tv_nsec / 1e9;
	if (start < 0)
		start = t;
	return t - start;
}

/* A slow computer (BMCOCO_SIM_FRAME_MS): the next frame's emulation, due
   once a frame has been shown, after start up (where BMCoco times the
   display). The first look at the clock after that sees it before. */
static double work_due;

double host_time(void)
{
	double t;
	if (live)
		now = real_time();
	t = now;
	now += work_due;
	work_due = 0.0;
	return t;
}

void host_sleep_us(unsigned us)
{
	if (live)
		usleep(us);
	else
		now += us / 1e6;
	tick();
}

static long yields;   /* host_yield() calls, for the Becker port's test */

void host_yield(void)
{
	yields++;
	if (live)
		now = real_time();
	else
		now += 1e-7;
}

/* ---- Sound ---------------------------------------------------------------- */

/* The output's rate: the VideoCore's 44100 Hz, or BMCOCO_SIM_RATE (48000
   for the Pi 4 and 5's HDMI, which take the latency at 44100 Hz). */
static unsigned hw_rate = 44100;
#define HW_RATE hw_rate
static int snd_open = 0;
static int snd_channels = 1;
static unsigned snd_capacity = 0;
static double snd_buffered = 0;   /* frames queued at the "VideoCore" */
static double snd_last = 0.0;
static long snd_written = 0, snd_underruns = 0, snd_writes = 0, snd_nonzero = 0;
static double snd_min_fill = 1e9, snd_max_fill = 0;

static void sound_advance(void)
{
	double played;
	if (!snd_open)
		return;
	if (live)
		now = real_time();
	played = (now - snd_last) * HW_RATE;
	snd_last = now;
	if (played > snd_buffered) {
		if (snd_written > HW_RATE) { /* ignore start up */
			snd_underruns++;
			fprintf(stderr, "[sim] frame %ld: audio underrun (%.0f frames short)\n",
			        frame, played - snd_buffered);
		}
		snd_buffered = 0;
	} else {
		snd_buffered -= played;
	}
}

unsigned host_sound_open(unsigned freq, int channels, unsigned latency_frames)
{
	const char *rate = getenv("BMCOCO_SIM_RATE");
	(void) freq;
	if (rate != NULL && atoi(rate) >= 8000)
		hw_rate = (unsigned) atoi(rate);
	snd_open = 1;
	snd_channels = channels;
	snd_capacity = (unsigned) ((unsigned long) latency_frames * hw_rate / 44100);
	snd_last = now;
	fprintf(stderr, "[sim] sound open: %d channel(s), %u frames\n", channels, snd_capacity);
	return HW_RATE;
}

void host_sound_close(void) {}

unsigned host_sound_free_frames(void)
{
	sound_advance();
	double cap = snd_capacity;
	return snd_buffered >= cap ? 0 : (unsigned) (cap - snd_buffered);
}

/* BMCOCO_SIM_WAV: the sound, as written, in a WAV file. */
static FILE *wav;
static unsigned long wav_bytes;

static void wav_header(void)
{
	unsigned rate = HW_RATE, ch = (unsigned) snd_channels, bytes = (unsigned) wav_bytes;
	unsigned char h[44] = "RIFF....WAVEfmt \x10\0\0\0\1\0";
	unsigned v[] = {36 + bytes, 0, 0};
	(void) v;
	memcpy(h + 4, &(unsigned){36 + bytes}, 4);
	h[22] = (unsigned char) ch; h[23] = 0;
	memcpy(h + 24, &rate, 4);
	memcpy(h + 28, &(unsigned){rate * ch * 2}, 4);
	h[32] = (unsigned char) (ch * 2); h[33] = 0; h[34] = 16; h[35] = 0;
	memcpy(h + 36, "data", 4);
	memcpy(h + 40, &bytes, 4);
	fseek(wav, 0, SEEK_SET);
	fwrite(h, 1, 44, wav);
	fseek(wav, 0, SEEK_END);
}

static void wav_close(void)
{
	if (wav != NULL) {
		wav_header();
		fclose(wav);
		wav = NULL;
	}
}

static void wav_write(const int16_t *samples, unsigned frames)
{
	const char *name;
	if (wav == NULL) {
		name = getenv("BMCOCO_SIM_WAV");
		if (name == NULL || (wav = fopen(name, "wb")) == NULL)
			return;
		wav_header();
		atexit(wav_close);
	}
	fwrite(samples, 2, frames * snd_channels, wav);
	wav_bytes += frames * snd_channels * 2;
}

void host_sound_write(const int16_t *samples, unsigned frames)
{
	wav_write(samples, frames);

	unsigned i;
	sound_advance();
	if (live)
		live_audio(samples, frames * snd_channels);
	for (i = 0; i < frames * snd_channels; i++)
		if (samples[i] != samples[0])
			snd_nonzero++;
	if (snd_written > HW_RATE * 2) {
		if (snd_buffered < snd_min_fill) snd_min_fill = snd_buffered;
	}
	snd_buffered += frames;
	snd_written += frames;
	snd_writes++;
	if (snd_written > HW_RATE * 2) {
		if (snd_buffered > snd_max_fill) snd_max_fill = snd_buffered;
	}
}

/* ---- Video ---------------------------------------------------------------- */

static uint16_t *fb;
static int fb_w, fb_h, fb_pitch;
static int view_x, view_y, view_w, view_h;

int host_video_init(int width, int height, uint16_t **pixels, int *pitch)
{
	fb_w = width;
	fb_h = height;
	fb_pitch = width;
	fb = calloc(width * height, 2);
	*pixels = fb;
	*pitch = width * 2;
	return 0;
}

void host_video_set_view(int x, int y, int w, int h, double aspect)
{
	view_x = x; view_y = y; view_w = w; view_h = h;
	fprintf(stderr, "[sim] view %dx%d at %d,%d aspect %.3f\n", w, h, x, y, aspect);
}

/* Saves the visible screen with each line twice, so it looks as on a TV. */
static void screenshot(const char *name)
{
	FILE *f = fopen(name, "wb");
	int x, y, r;
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", view_w, view_h * 2);
	for (y = view_y; y < view_y + view_h; y++)
		for (r = 0; r < 2; r++)
			for (x = view_x; x < view_x + view_w; x++) {
				uint16_t c = fb[y * fb_pitch + x];
				fputc(((c >> 11) & 0x1f) * 255 / 31, f);
				fputc(((c >> 5) & 0x3f) * 255 / 63, f);
				fputc((c & 0x1f) * 255 / 31, f);
			}
	fclose(f);
	fprintf(stderr, "[sim] frame %ld: saved %s\n", frame, name);
}

/* ---- Input ---------------------------------------------------------------- */

#define QSIZE 1024
static int q_usage[QSIZE], q_pressed[QSIZE];
static int q_head, q_tail;
static unsigned char key_state[256];
static int pads[HOST_PADS] = {-1, -1, -1, -1};
static int pad_axes[HOST_PADS][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
static int gpio[2];

static void push_key(int usage, int pressed)
{
	q_usage[q_head] = usage;
	q_pressed[q_head] = pressed;
	q_head = (q_head + 1) % QSIZE;
}

int host_key_event(int *usage, int *pressed)
{
	tick();
	if (q_tail == q_head)
		return 0;
	*usage = q_usage[q_tail];
	*pressed = q_pressed[q_tail];
	key_state[*usage] = (unsigned char) *pressed;
	q_tail = (q_tail + 1) % QSIZE;
	return 1;
}

int host_key_down(int usage) { return key_state[usage & 0xff]; }

unsigned host_key_modifiers(void)
{
	unsigned m = 0;
	int i;
	for (i = 0; i < 8; i++)
		if (key_state[0xe0 + i])
			m |= 1u << i;
	return m;
}

int host_pad_state(int pad) { return pad >= 0 && pad < HOST_PADS ? pads[pad] : -1; }
int host_pad_axis(int pad, int axis)
{
	if (pad < 0 || pad >= HOST_PADS || axis < 0 || axis > 1 || pads[pad] < 0)
		return -1;
	return pad_axes[pad][axis];
}

int host_gpio_joystick(int port) { return port >= 0 && port < 2 ? gpio[port] : 0; }

/* The USB sticks are the folders usb/, usb2/ and usb3/ in the test's
   directory. BMCOCO_USB=N has the first N plugged in from the start; the
   script's "usb" command plugs one in or pulls it out. */
static unsigned usb_stick[HOST_USB_STICKS];
static unsigned usb_sticks;
static int usb_started;

static void usb_start(void)
{
	const char *env = getenv("BMCOCO_USB");
	int n, count = env ? atoi(env) : 0;
	if (usb_started)
		return;
	usb_started = 1;
	for (n = 0; n < count && n < HOST_USB_STICKS; n++)
		usb_stick[n] = ++usb_sticks;
}

unsigned host_usb_stick(int n)
{
	usb_start();
	return n >= 0 && n < HOST_USB_STICKS ? usb_stick[n] : 0;
}

const char *host_usb_root(int n)
{
	static const char *const root[HOST_USB_STICKS] = {"usb/", "usb2/", "usb3/"};
	return n >= 0 && n < HOST_USB_STICKS ? root[n] : NULL;
}

static int mouse_dx, mouse_dy, mouse_buttons, mouse_seen;

int host_mouse_read(int *dx, int *dy, int *buttons)
{
	if (!mouse_seen)
		return 0;
	*dx = mouse_dx;
	*dy = mouse_dy;
	*buttons = mouse_buttons;
	mouse_dx = mouse_dy = 0;
	return 1;
}

/* For live.c, and the script's mouse command. */
void sim_mouse(int dx, int dy, int buttons)
{
	mouse_dx += dx;
	mouse_dy += dy;
	mouse_buttons = buttons;
	mouse_seen = 1;
}

/* US layout: character to (usage, shift). */
static int char_usage(int c, int *shift)
{
	static const char *row = "1234567890";
	static const char *shifted_row = "!@#$%^&*()";
	static const struct { char c, s; int u; } sym[] = {
		{'-', '_', 0x2d}, {'=', '+', 0x2e}, {'[', '{', 0x2f}, {']', '}', 0x30},
		{'\\', '|', 0x31}, {';', ':', 0x33}, {'\'', '"', 0x34}, {',', '<', 0x36},
		{'.', '>', 0x37}, {'/', '?', 0x38}, {0, 0, 0}
	};
	const char *p;
	int i;
	*shift = 0;
	if (c >= 'a' && c <= 'z') return 0x04 + c - 'a';
	if (c >= 'A' && c <= 'Z') { *shift = 1; return 0x04 + c - 'A'; }
	if (c == ' ') return 0x2c;
	if (c == '\n') return 0x28;
	if ((p = strchr(row, c)) != NULL) return 0x1e + (int) (p - row);
	if ((p = strchr(shifted_row, c)) != NULL) { *shift = 1; return 0x1e + (int) (p - shifted_row); }
	for (i = 0; sym[i].c; i++) {
		if (sym[i].c == c) return sym[i].u;
		if (sym[i].s == c) { *shift = 1; return sym[i].u; }
	}
	return 0;
}

/* Pending typed text: each key held for 3 frames and released for 3, about
   as fast as a quick typist, and slow enough for Color BASIC's keyboard
   scan. */
static char typing[1024];
static int typing_pos = -1, typing_up = 0, typing_wait = 0;

static void type_step(void)
{
	int shift, u;
	if (typing_pos < 0)
		return;
	if (typing_wait > 0) {
		typing_wait--;
		return;
	}
	typing_wait = 2;
	if (typing_up) {
		u = char_usage(typing[typing_pos], &shift);
		push_key(u, 0);
		if (shift) push_key(0xe1, 0);
		typing_up = 0;
		if (typing[++typing_pos] == '\0')
			typing_pos = -1;
		return;
	}
	u = char_usage(typing[typing_pos], &shift);
	if (shift) push_key(0xe1, 1);
	push_key(u, 1);
	typing_up = 1;
}

/* ---- The web UI's media and capture requests ------------------------------- */

static int capture_asked;
static unsigned media_ticket;
static int media_asked;

static void web_media_command(const char *args)
{
	char path[300] = "";
	int unit = 0, queued;
	if (strcmp(args, "capture") == 0) {
		queued = bmcoco_request_screen_capture();
		capture_asked |= queued;
	} else if (strcmp(args, "media") == 0) {
		media_ticket = bmcoco_request_media();
		media_asked = 1;
		return;
	} else if (sscanf(args, "disk %d %299[^\n]", &unit, path) == 2) {
		queued = bmcoco_request_disk_insert(unit, path);
	} else if (sscanf(args, "hd %d %299[^\n]", &unit, path) == 2) {
		queued = bmcoco_request_hard_disk_insert(unit, path);
	} else if (sscanf(args, "tape %299[^\n]", path) == 1) {
		queued = bmcoco_request_tape_insert(path);
	} else if (sscanf(args, "eject disk %d", &unit) == 1) {
		queued = bmcoco_request_disk_eject(unit);
	} else if (sscanf(args, "eject hd %d", &unit) == 1) {
		queued = bmcoco_request_hard_disk_eject(unit);
	} else if (strcmp(args, "eject tape") == 0) {
		queued = bmcoco_request_tape_eject();
	} else if (strcmp(args, "eject cart") == 0) {
		queued = bmcoco_request_cart_eject();
	} else {
		fprintf(stderr, "[sim] invalid webui command: %s\n", args);
		exit(1);
	}
	if (!queued)
		fprintf(stderr, "[sim] frame %ld: refused: webui %s\n", frame, args);
}

/* Prints the answers when the emulator has given them. */
static void web_answers(void)
{
	if (capture_asked) {
		char name[BMCOCO_CAPTURE_FILENAME_MAX] = "";
		enum bmcoco_capture_result r = bmcoco_screen_capture_result(name, 0);
		if (r != BMCOCO_CAPTURE_PENDING) {
			fprintf(stderr, "[sim] frame %ld: capture %s\n", frame,
			        r == BMCOCO_CAPTURE_SAVED ? name : "failed");
			capture_asked = 0;
		}
	}
	if (media_asked) {
		static struct bmcoco_media m;
		if (bmcoco_media_get(media_ticket, &m)) {
			fprintf(stderr, "[sim] frame %ld: media 0=[%s] 1=[%s] 2=[%s] 3=[%s] cart=[%s] "
			        "file=[%s] tape=[%s] hd0=[%s] hd1=[%s] interface=[%s]\n", frame,
			        m.drive[0], m.drive[1], m.drive[2], m.drive[3], m.cart, m.cart_file,
			        m.cassette, m.hard_disk[0], m.hard_disk[1], m.hard_disk_interface);
			media_asked = 0;
		}
	}
}

/* ---- Script ----------------------------------------------------------------- */

static char line[1100];
static int have_line = 0;
static long line_frame = -1;

static void run_script(void)
{
	web_answers();
	for (;;) {
		char cmd[32];
		int n;
		if (!have_line) {
			if (!fgets(line, sizeof(line), stdin)) {
				line_frame = -1;
				return;
			}
			line[strcspn(line, "\r\n")] = '\0';
			if (line[0] == '#' || line[0] == '\0')
				continue;
			have_line = 1;
			line_frame = atol(line);
		}
		if (frame < line_frame)
			return;
		have_line = 0;
		if (sscanf(line, "%*ld %31s%n", cmd, &n) != 1)
			continue;
		if (strcmp(cmd, "key") == 0) {
			int usage, pressed;
			sscanf(line + n, "%i %d", &usage, &pressed);
			push_key(usage, pressed);
		} else if (strcmp(cmd, "type") == 0) {
			strncpy(typing, line + n + 1, sizeof(typing) - 2);
			/* "\n" in the script means Return */
			{
				char *p;
				while ((p = strstr(typing, "\\n")) != NULL) {
					*p = '\n';
					memmove(p + 1, p + 2, strlen(p + 2) + 1);
				}
			}
			typing_pos = 0;
			typing_up = 0;
		} else if (strcmp(cmd, "pad") == 0) {
			int pad, bits;
			sscanf(line + n, "%d %i", &pad, &bits);
			pads[pad] = bits;
		} else if (strcmp(cmd, "axis") == 0) {
			int pad, x, y;
			sscanf(line + n, "%d %d %d", &pad, &x, &y);
			pad_axes[pad][0] = x;
			pad_axes[pad][1] = y;
		} else if (strcmp(cmd, "mouse") == 0) {
			int dx, dy, b;
			sscanf(line + n, "%d %d %d", &dx, &dy, &b);
			sim_mouse(dx, dy, b);
		} else if (strcmp(cmd, "gpio") == 0) {
			int port, bits;
			sscanf(line + n, "%d %i", &port, &bits);
			gpio[port & 1] = bits;
		} else if (strcmp(cmd, "usb") == 0) {
			int stick, in;
			if (sscanf(line + n, "%d %d", &stick, &in) != 2 || stick < 1 || stick > HOST_USB_STICKS) {
				fprintf(stderr, "[sim] invalid usb command: %s\n", line);
				exit(1);
			}
			usb_start();
			usb_stick[stick - 1] = in ? ++usb_sticks : 0;
		} else if (strcmp(cmd, "run") == 0) {
			emu_autostart_interrupt(line + n + 1);
		} else if (strcmp(cmd, "shot") == 0) {
			screenshot(line + n + 1);
		} else if (strcmp(cmd, "webui") == 0) {
			if (strstr(line + n, "reboot"))
				bmcoco_request_power(0);
			else if (strstr(line + n, "coldstart"))
				bmcoco_request_coldstart();
			else
				web_media_command(line + n + 1);
		} else if (strcmp(cmd, "audio") == 0) {
			fprintf(stderr, "[sim] frame %ld: audio written %ld frames in %ld writes, "
			        "queue before write min %.0f, after write max %.0f, underruns %ld, "
			        "changing samples %ld\n",
			        frame, snd_written, snd_writes, snd_min_fill, snd_max_fill, snd_underruns,
			        snd_nonzero);
			fprintf(stderr, "[sim] frame %ld: %ld frames presented\n", frame, presents);
		} else if (strcmp(cmd, "peek") == 0) {
			/* Reads the RAM itself, not through the machine's bus,
			   which would disturb an instruction half done: finds
			   the 4 byte MARKER and prints the COUNT bytes after it. */
			char marker[8] = "";
			unsigned count = 1, i;
			struct ram *ram = NULL;
			const uint8_t *found = NULL;
			sscanf(line + n, "%7s %u", marker, &count);
			if (xroar.machine)
				ram = (struct ram *) part_component_by_id(&xroar.machine->part, "RAM");
			for (unsigned b = 0; ram && !found && b < ram->nbanks; b++) {
				const uint8_t *d = ram->d[b];
				for (size_t k = 0; d && k + 4 + count <= ram->bank_nelems; k++)
					if (memcmp(d + k, marker, 4) == 0) {
						found = d + k + 4;
						break;
					}
			}
			fprintf(stderr, "[sim] frame %ld: peek %s:", frame, marker);
			for (i = 0; found && i < count; i++)
				fprintf(stderr, " %02x", found[i]);
			fprintf(stderr, "%s\n", found ? "" : " not found");
		} else if (strcmp(cmd, "quit") == 0) {
			fprintf(stderr, "[sim] %ld yields between frames\n", yields);
			fprintf(stderr, "[sim] %ld TCP sends, %ld bytes\n", tcp_sends, tcp_bytes);
			fprintf(stderr, "[sim] quit at frame %ld (%.2f s)\n", frame, now);
			exit(0);
		}
	}
}

/* The script runs on display frames counted from the virtual clock, so it
   keeps going while the emulator sleeps (in its menus, for example). */
static void tick(void)
{
	if (live) {
		now = real_time();
		live_poll();
		return;
	}
	long f = (long) (now * refresh + 1e-6);
	while (frame < f) {
		frame++;
		type_step();
		run_script();
	}
	if (frame > 2000000)
		exit(1);
}

static void cpu_report(void)
{
	static double last, sum;
	static int frames, on = -1;
	struct timespec ts;
	double t;
	if (on < 0)
		on = getenv("BMCOCO_SIM_CPU") != NULL;
	if (!on)
		return;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	t = ts.tv_sec + ts.tv_nsec / 1e9;
	if (last > 0.0)
		sum += t - last;
	last = t;
	if (++frames == 60) {
		fprintf(stderr, "[sim] frame %ld: %.2f ms CPU a frame\n", frame, sum * 1000.0 / frames);
		sum = 0.0;
		frames = 0;
	}
}

void host_video_present(int wait_vsync)
{
	presents++;
	cpu_report();
	if (live) {
		if (wait_vsync) {
			/* Wait for the next refresh of a 60 Hz display. */
			double period = 1.0 / refresh;
			double t = real_time();
			double next = ((long) (t / period) + 1) * period;
			usleep((useconds_t) ((next - t) * 1e6));
		}
		frame++;
		tick();
		return;
	}
	if (refresh_later > 0 && frame == 30)
		refresh = refresh_later;
	if (wait_vsync) {
		/* Wait for the next vertical blank of the virtual display. */
		double period = 1.0 / refresh;
		now = ((long) (now / period + 1e-6) + 1) * period;
	} else {
		now += 1e-4;
	}
	if (frame >= 30)
		work_due = frame_work;
	tick();
}

/* ---- System ----------------------------------------------------------------- */

/* TCP connections open (see host_tcp_connect() below). */
#define SIM_TCP_MAX 16
static int sim_tcp_open[SIM_TCP_MAX];
static int sim_tcp_count;

void host_reboot(void)
{
	fprintf(stderr, "[sim] %ld yields between frames\n", yields);
	fprintf(stderr, "[sim] reboot requested at frame %ld, %d connection(s) open\n", frame, sim_tcp_count);
	exit(0);
}

void host_power_off(void)
{
	fprintf(stderr, "[sim] %ld yields between frames\n", yields);
	fprintf(stderr, "[sim] power off requested at frame %ld, %d connection(s) open\n", frame, sim_tcp_count);
	exit(0);
}

int host_network_address(char *address, unsigned size)
{
	const char *ip = getenv("BMCOCO_IP");
	if (ip == NULL || frame < 100)
		return 0;
	snprintf(address, size, "%s", ip);
	return 1;
}

/* A thread here (a Circle task on the Pi). */
struct background {
	void (*fn)(void *);
	void *arg;
};

static void *background_thread(void *p)
{
	struct background job = *(struct background *)p;
	long due = frame + connect_frames;
	free(p);
	while (frame < due)
		usleep(1000);
	job.fn(job.arg);
	return NULL;
}

/* TCP connections (host.h): the PC's own sockets; a connection is the
   socket. Those open are counted (sim_tcp_count, above), for the log at
   a reboot; connections are made in background threads. */
static pthread_mutex_t sim_tcp_lock = PTHREAD_MUTEX_INITIALIZER;

static void sim_tcp_opened(int fd)
{
	pthread_mutex_lock(&sim_tcp_lock);
	if (sim_tcp_count < SIM_TCP_MAX)
		sim_tcp_open[sim_tcp_count++] = fd;
	pthread_mutex_unlock(&sim_tcp_lock);
}

/* FALSE if FD wasn't open. */
static int sim_tcp_closed(int fd)
{
	int i, found = 0;
	pthread_mutex_lock(&sim_tcp_lock);
	for (i = 0; i < sim_tcp_count; i++)
		if (sim_tcp_open[i] == fd) {
			sim_tcp_open[i] = sim_tcp_open[--sim_tcp_count];
			found = 1;
			break;
		}
	pthread_mutex_unlock(&sim_tcp_lock);
	return found;
}

int host_tcp_connect(const char *host, const char *port)
{
	struct addrinfo hints, *info = NULL;
	int fd;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port, &hints, &info) != 0 || info == NULL)
		return -2;
	fd = socket(info->ai_family, info->ai_socktype, info->ai_protocol);
	if (fd >= 0 && connect(fd, info->ai_addr, info->ai_addrlen) < 0) {
		close(fd);
		fd = -1;
	}
	freeaddrinfo(info);
	if (fd >= 0)
		sim_tcp_opened(fd);
	return fd < 0 ? -1 : fd;
}

int host_tcp_recv(int connection, void *buffer, unsigned size)
{
	ssize_t got = recv(connection, buffer, size, MSG_DONTWAIT);
	if (got > 0)
		return (int) got;
	if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
		return 0;
	return -1;   /* closed, or broken */
}

int host_tcp_send(int connection, const void *buffer, unsigned size)
{
	ssize_t sent;
	if (size == 0)
		return 0;
#ifdef MSG_NOSIGNAL
	sent = send(connection, buffer, size, MSG_DONTWAIT | MSG_NOSIGNAL);
#else
	sent = send(connection, buffer, size, MSG_DONTWAIT);
#endif
	if (sent > 0) {
		tcp_sends++;
		tcp_bytes += sent;
	}
	if (sent >= 0)
		return (int) sent;
	return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
}

/* The PC's own TCP decides when it sends a lost packet again: only noted. */
void host_tcp_set_min_resend(int connection, unsigned ms)
{
	fprintf(stderr, "[sim] connection %d: lost packets sent again after %u ms at least\n",
	        connection, ms);
}

void host_tcp_close(int connection)
{
	if (connection >= 0) {
		sim_tcp_closed(connection);
		close(connection);
	}
}

void host_tcp_close_all(void)
{
	int fd;
	fprintf(stderr, "[sim] closing all connections: %d open\n", sim_tcp_count);
	for (;;) {
		pthread_mutex_lock(&sim_tcp_lock);
		fd = sim_tcp_count > 0 ? sim_tcp_open[0] : -1;
		pthread_mutex_unlock(&sim_tcp_lock);
		if (fd < 0)
			break;
		host_tcp_close(fd);
	}
}

int host_run_in_background(void (*fn)(void *arg), void *arg)
{
	struct background *job = malloc(sizeof(*job));
	pthread_t thread;
	if (job == NULL)
		return 0;
	job->fn = fn;
	job->arg = arg;
	if (pthread_create(&thread, NULL, background_thread, job) != 0) {
		free(job);
		return 0;
	}
	pthread_detach(thread);
	return 1;
}

void host_network_status(char *text, unsigned size)
{
	char ip[32];
	if (host_network_address(ip, sizeof(ip)))
		snprintf(text, size, "Wi-Fi %s", ip);
	else
		snprintf(text, size, "Off");
}

/* The network clock: the Mac's own, set, once the pretend network is on;
   Sync Time Now shows "syncing" for two seconds. */
static double clock_sync_until;

enum host_clock_state host_clock_status(int *minute, unsigned *retry)
{
	char ip[32];
	time_t now = time(NULL);
	struct tm tm;
	*retry = 0;
	*minute = -1;
	if (!host_network_address(ip, sizeof(ip)))
		return HOST_CLOCK_OFF;
	localtime_r(&now, &tm);
	*minute = tm.tm_hour * 60 + tm.tm_min;
	return host_time() < clock_sync_until ? HOST_CLOCK_SYNCING : HOST_CLOCK_IDLE;
}

void host_clock_sync(void)
{
	clock_sync_until = host_time() + 2.0;
}

/* BMCOCO_WIFI=1 pretends Wi-Fi is running, with a few networks around. */
int host_wifi_scan(struct host_wifi_ap *aps, int max)
{
	static const struct host_wifi_ap found[] = {
		{"CoffeeShop", -71, 0},
		{"StdWiFiPoint", -48, 1},
		{"A very long network name, 32 ch", -80, 1},
		{"CoCoNet", -60, 0},
	};
	int i, n = (int) (sizeof(found) / sizeof(found[0]));
	if (getenv("BMCOCO_WIFI") == NULL)
		return -1;
	for (i = 0; i < n && i < max; i++)
		aps[i] = found[i];
	return i;
}

const char *host_model_name(void)
{
	return "Host simulator";
}

void host_display_size(int *width, int *height)
{
	*width = 1280;
	*height = 720;
}

int host_display_match_rate(double fps)
{
	(void) fps;
	return 0;
}

int host_display_resolution_choice(void)
{
	return 0;
}

void host_log(const char *message)
{
	fprintf(stderr, "[log] %s\n", message);
}

static int log_destination = HOST_LOG_OFF;

int host_log_destination(void)
{
	return log_destination;
}

int host_set_log_destination(int destination)
{
	static const char *const names[] = {"off", "uart", "file"};
	fprintf(stderr, "[sim] logging: %s\n", names[destination]);
	log_destination = destination;
	return 1;
}

extern void bmcoco_main(void);

/* For live.c */
void sim_push_key(int usage, int pressed)
{
	push_key(usage & 0xff, pressed);
}

void sim_set_pad(int pad, int bits, int x, int y)
{
	if (pad < 0 || pad >= HOST_PADS)
		return;
	pads[pad] = bits;
	pad_axes[pad][0] = x;
	pad_axes[pad][1] = y;
}

const uint16_t *sim_screen(int *w, int *h, int *pitch)
{
	*w = view_w;
	*h = view_h;
	*pitch = fb_pitch;
	return fb ? fb + view_y * fb_pitch + view_x : NULL;
}

int main(void)
{
	const char *r = getenv("BMCOCO_LIVE");
	if (r) {
		live = 1;
		if (!live_init(atoi(r)))
			return 1;
	}
	r = getenv("BMCOCO_REFRESH");
	if (r)
		refresh = atof(r);
	r = getenv("BMCOCO_SIM_FRAME_MS");
	if (r != NULL)
		frame_work = atof(r) / 1000.0;
	r = getenv("BMCOCO_SIM_CONNECT_FRAMES");
	if (r)
		connect_frames = atol(r);
	r = getenv("BMCOCO_REFRESH_LATER");
	if (r)
		refresh_later = atof(r);
	load_settings();
	bmcoco_main();
	return 0;
}
