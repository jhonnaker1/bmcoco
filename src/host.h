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
 * host.h - services the Circle kernel provides to the emulator.
 *
 * The emulator (XRoar and the port in src/port/) is C and runs on core 1.
 * Everything it needs from the hardware goes through these functions, which
 * are implemented in src/kernel.cpp.
 */

#ifndef BMCOCO_HOST_H_
#define BMCOCO_HOST_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Options (cmdline.txt) ---------------------------------------------- */

const char *host_option(const char *name, const char *default_value);
int host_option_int(const char *name, int default_value);
double host_option_double(const char *name, double default_value);
/* Changes a setting, which then wins over cmdline.txt; host_options_save()
   writes the settings to bmcoco.cfg on the SD card. Both return 0 on
   failure. */
int host_option_set(const char *name, const char *value);
int host_options_save(void);

/* ---- Time ---------------------------------------------------------------- */

/* Seconds since boot. */
double host_time(void);
void host_sleep_us(unsigned us);
/* Lets Circle's tasks (VCHIQ, USB) run. Call regularly. */
void host_yield(void);

/* ---- Video --------------------------------------------------------------- */

/* Allocates the emulator's RGB565 frame buffer. PITCH is in bytes. */
int host_video_init(int width, int height, uint16_t **pixels, int *pitch);
/* Area of the frame buffer that is shown, and its display aspect ratio
   (width / height). */
void host_video_set_view(int x, int y, int w, int h, double aspect);
/* Shows the frame buffer. With WAIT_VSYNC, returns after the next vertical
   blank, which paces the emulation to the display. */
void host_video_present(int wait_vsync);

/* ---- Sound --------------------------------------------------------------- */

/* Opens audio output; returns the sample rate in use (0 on failure). */
unsigned host_sound_open(unsigned freq, int channels, unsigned latency_frames);
void host_sound_close(void);
/* Frames that can be written without exceeding the latency. */
unsigned host_sound_free_frames(void);
void host_sound_write(const int16_t *samples, unsigned frames);

/* ---- Input --------------------------------------------------------------- */

/* Pops the next keyboard event: USB HID usage code and pressed (1) or
   released (0). Returns 0 when there are no more events. */
int host_key_event(int *usage, int *pressed);
/* Is the key with this USB HID usage code down? */
int host_key_down(int usage);
/* USB HID modifier byte (bit 0 left ctrl ... bit 7 right GUI). */
unsigned host_key_modifiers(void);

#define HOST_JOY_UP     0x01
#define HOST_JOY_DOWN   0x02
#define HOST_JOY_LEFT   0x04
#define HOST_JOY_RIGHT  0x08
#define HOST_JOY_FIRE   0x10

#define HOST_PADS 4

/* Gamepad buttons, in a layout common to all pads. */
#define HOST_PAD_A       0x0001  /* bottom face button */
#define HOST_PAD_B       0x0002  /* right face button */
#define HOST_PAD_X       0x0004  /* left face button */
#define HOST_PAD_Y       0x0008  /* top face button */
#define HOST_PAD_L       0x0010
#define HOST_PAD_R       0x0020
#define HOST_PAD_SELECT  0x0040
#define HOST_PAD_START   0x0080
#define HOST_PAD_HOME    0x0100
#define HOST_PAD_UP      0x1000
#define HOST_PAD_DOWN    0x2000
#define HOST_PAD_LEFT    0x4000
#define HOST_PAD_RIGHT   0x8000

/* State of USB gamepad PAD (0..HOST_PADS-1) as HOST_PAD_* bits, or -1 if no
   pad is connected there. */
int host_pad_state(int pad);

/* Position of the left analog stick of USB gamepad PAD, AXIS 0 (x) or 1 (y),
   from 0 (left/up) to 65535 (right/down), or -1 if the pad has no analog
   stick (or none is connected there). */
int host_pad_axis(int pad, int axis);

/* USB mice: how far they moved since last asked, and the buttons held
   (bit 0 left, 1 right, 2 middle). Returns 0 if there is no mouse. */
int host_mouse_read(int *dx, int *dy, int *buttons);

/* State of the joystick wired to GPIO port PORT (0 or 1), as HOST_JOY_* bits.
   Always 0 when GPIO joysticks are disabled. */
int host_gpio_joystick(int port);

/* ---- USB sticks ---------------------------------------------------------- */

#define HOST_USB_STICKS 3

/* A number for USB stick N (0..HOST_USB_STICKS-1) plugged in now,
   different for each stick plugged in since boot, or 0 when there is
   none. */
unsigned host_usb_stick(int n);
/* The directory holding stick N's files ("USB:/", "USB2:/", "USB3:/"). */
const char *host_usb_root(int n);

/* ---- System -------------------------------------------------------------- */

void host_reboot(void);
void host_power_off(void);
/* The Pi's IP address as text, when the network is up. Returns 0 if not. */
int host_network_address(char *address, unsigned size);
/* Network state for people: "Wi-Fi 192.168.1.50", "Off", "Ethernet:
   waiting for address"... */
void host_network_status(char *text, unsigned size);
/* The network clock (network_time_sync.cpp): off (no network), waiting
   for the network, looking the time up, or idle between lookups. */
enum host_clock_state {
	HOST_CLOCK_OFF, HOST_CLOCK_WAITING, HOST_CLOCK_SYNCING, HOST_CLOCK_IDLE
};
/* The local minute of the day (-1 until the clock is set) and, while idle,
   the seconds until the next lookup. */
enum host_clock_state host_clock_status(int *minute, unsigned *retry);
/* Looks the time up now (Sync Time Now). */
void host_clock_sync(void);
/* Runs FN(ARG) in the background, for work that waits on the network
   (connecting to a server that doesn't answer takes minutes), which the
   emulator must not wait for. On the Pi it is a Circle task: it runs
   while the emulator waits for the next frame, and whenever it waits
   itself the emulator goes on. Returns 0 if it can't be started. */
int host_run_in_background(void (*fn)(void *arg), void *arg);
/* TCP connections (the Becker port's, to a DriveWire server). On the Pi
   they are Circle's own sockets, not the C library's: its socket calls
   hold the lock on the table of open files while they wait (connect()
   for seconds or minutes), so that a file opened meanwhile (a ROM, a
   disk) would wait for ever, and the Pi with it.
   host_tcp_connect() looks HOST up and connects to PORT, waiting for it
   (run it in the background); it returns a connection (0 or more), -1 if
   it can't connect, or -2 if there is no such host. host_tcp_recv() and
   host_tcp_send() never wait: they return the bytes received or taken (0
   if none just now), or -1 if the connection is closed or broken. */
int host_tcp_connect(const char *host, const char *port);
int host_tcp_recv(int connection, void *buffer, unsigned size);
int host_tcp_send(int connection, const void *buffer, unsigned size);
void host_tcp_close(int connection);
/* After a lost packet, sends it again no sooner than MS milliseconds
   (TCP's minimum retransmission timeout; Circle's default is 1 s, as RFC
   6298 has it): for a connection to a server that gives up sooner (a
   FujiNet waits 500 ms for each byte of a command). */
void host_tcp_set_min_resend(int connection, unsigned ms);
/* Closes every connection (but those still being made), and waits a
   moment for the far ends to be told: before a reboot or shut down, so
   that a server isn't left holding a connection nobody will use (a
   DriveWire server would for hours). */
void host_tcp_close_all(void);
/* A Wi-Fi network found by host_wifi_scan(). signal is in dBm. */
struct host_wifi_ap {
	char ssid[33];
	int signal;
	int secure;
};
/* Scans for Wi-Fi networks for a few seconds. Returns how many it found
   (up to MAX), or -1 if Wi-Fi isn't running (it starts only when it is the
   selected network). */
int host_wifi_scan(struct host_wifi_ap *aps, int max);
/* "Raspberry Pi 3 Model B+" */
const char *host_model_name(void);
/* The display's size in pixels. */
void host_display_size(int *width, int *height);
/* Asks for the display to refresh at FPS frames a second, where the host
   can set the video mode (the Pi 4 and 5 with video_driver=kms). Returns
   TRUE if the mode was changed; the refresh rate should then be measured
   again. On the Pi 5 the "resolution" setting (auto, 1920x1080 or
   1280x720) also chooses the mode's size. */
int host_display_match_rate(double fps);
/* TRUE if the "resolution" setting applies (the Pi 5 with
   video_driver=kms). */
int host_display_resolution_choice(void);
/* Writes a line of text to the log. */
void host_log(const char *message);

/* Where the log goes (enable_logging=off|uart|file). */
#define HOST_LOG_OFF  0
#define HOST_LOG_UART 1  /* serial port, GPIO14/15 at 115200 */
#define HOST_LOG_FILE 2  /* serial port and /bmcoco.log on the SD card */
int host_log_destination(void);
/* Changes it at once. Returns 0 if the log file cannot be opened. */
int host_set_log_destination(int destination);

#ifdef __cplusplus
}
#endif

#endif /* BMCOCO_HOST_H_ */
