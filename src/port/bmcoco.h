/*
 * bmcoco.h - shared declarations for the BMCoco XRoar port.
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#ifndef BMCOCO_PORT_H_
#define BMCOCO_PORT_H_

#include <stdbool.h>
#include <stdint.h>

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

/* USB HID usage codes (keyboard page) that BMCoco itself uses. */
enum {
	USAGE_A = 0x04,
	USAGE_RETURN = 0x28, USAGE_ESCAPE = 0x29, USAGE_BACKSPACE = 0x2a,
	USAGE_TAB = 0x2b, USAGE_SPACE = 0x2c,
	USAGE_F1 = 0x3a, USAGE_F9 = 0x42, USAGE_F10 = 0x43, USAGE_F11 = 0x44,
	USAGE_F12 = 0x45, USAGE_PRINT_SCREEN = 0x46, USAGE_PAUSE = 0x48, USAGE_HOME = 0x4a, USAGE_PAGEUP = 0x4b,
	USAGE_DELETE = 0x4c, USAGE_END = 0x4d, USAGE_PAGEDOWN = 0x4e,
	USAGE_RIGHT = 0x4f, USAGE_LEFT = 0x50, USAGE_DOWN = 0x51, USAGE_UP = 0x52,
	USAGE_KP_ENTER = 0x58, USAGE_POWER = 0x66,
	USAGE_LCTRL = 0xe0, USAGE_LSHIFT = 0xe1, USAGE_LALT = 0xe2,
	USAGE_RCTRL = 0xe4, USAGE_RSHIFT = 0xe5, USAGE_RALT = 0xe6
};

/* Keys BMCoco keeps for itself; everything else goes to the CoCo. */
#define KEY_MENU   USAGE_F12
#define KEY_TURBO  USAGE_F11
#define KEY_RESET  USAGE_F10
/* A screen capture: Print Screen, or F9 on keyboards without it. */
#define KEY_CAPTURE USAGE_F9

/* platform.c */
void bmcoco_main(void);
const char *bmcoco_sd_root(void);
/* The emulator's frame buffer, for the on-screen display. */
uint16_t *bmcoco_framebuffer(int *pitch_px);
/* Shows the on-screen display's 640x240 area (TRUE) or the emulator's
   picture (FALSE). */
void bmcoco_osd_view(int on);
/* The picture turned clockwise: 0, 90, 180 or 270 degrees (rotate). Set
   returns FALSE if the change needs a reboot (to or from 90 or 270). */
int bmcoco_rotation(void);
int bmcoco_set_rotation(int degrees);
/* Called while a menu waits: keeps sound fed and runs network requests. */
void bmcoco_idle(void);
double bmcoco_refresh_rate(void);
double bmcoco_machine_rate(void);
int bmcoco_vsync_locked(void);
/* TRUE while frames take longer than the display's refresh and the clock
   paces instead; and how long they take, in % of a refresh (the smoothed
   average, and the most in the last 30 seconds). */
int bmcoco_overloaded(void);
void bmcoco_load(int *average, int *maximum);
void bmcoco_video_settings_changed(void);
/* The display's resolution setting changed (the Pi 5). */
void bmcoco_display_mode_changed(void);
void bmcoco_sound_settings_changed(void);
int bmcoco_turbo(void);
void bmcoco_set_turbo(int on);
/* Names of the ROM files the current machine needs and that are missing,
   or NULL if it has them all. */
/* The machine running, as XRoar describes it (for the web UI), or "". */
const char *bmcoco_machine_description(void);
const char *bmcoco_missing_roms(void);

/* platform.c: each machine's RAM, ROMs and cartridge from bmcoco.cfg
   (ram_, bas_, extbas_, cart_NAME), put onto its config again after the
   menu changes them; whether a CoCo 1 or 2 has Extended BASIC; the file
   a ROM name stands for. */
struct machine_config;
void bmcoco_apply_machine_settings(struct machine_config *mc);
int bmcoco_machine_extbas(struct machine_config *mc);
const char *bmcoco_rom_file(const char *name);
/* Reboot or power off, closing files first. */
void bmcoco_request_power(int power_off);
/* Web UI requests waiting to be done; menus close for them. */
int bmcoco_pending_requests(void);

/* menu.c: also for the web UI (web_requests.c). A hard disk image, with
   XRoar's IDE interface plugged in if no cartridge with hard disks is;
   returns why it can't, or NULL. Cartridge > None. What is in the machine,
   and what a screen capture is named after. */
const char *bmcoco_insert_hd(int drive, const char *path);
void bmcoco_eject_hd(int drive);
void bmcoco_unplug_cart(void);
struct bmcoco_media;
void bmcoco_media_read(struct bmcoco_media *media);
const char *bmcoco_capture_source(void);

/* screen_capture.c: a PNG of the picture in /screencaptures, taken in the
   next frame (Print Screen and F9), and each frame's check for one. */
struct vo_interface;
void bmcoco_capture_key(void);
/* The menu's Profiles page (menu_profiles.c). */
void bmcoco_profiles_menu(void);
void bmcoco_capture_frame(struct vo_interface *vo);

/* joystick.c: the CoCo's joysticks from gamepads and the GPIO header. */
extern struct joystick_module bmcoco_js_mod;
/* Gamepad buttons that type keys (X Space, Y Enter); called each frame. */
void bmcoco_pad_keys(void);
/* Which gamepad (0-3, -1 none) feeds joystick N (0 or 1). */
int bmcoco_joystick_pad(int n);
void bmcoco_joystick_settings_changed(void);
/* hires.c: the Tandy Hi-Res Joystick Interface with the USB mouse
   ("hjoy0"). */
struct joystick_submodule;
extern struct joystick_submodule bmcoco_js_hires;
void bmcoco_hires_define(void);
/* Watches the DAC for the Hi-Res Mouse, once a frame. */
void bmcoco_hires_frame(void);

/* The RS-232 Pak with its virtual modem (rs232.c): the rs232 option read
   again, and its work once a frame. */
void bmcoco_rs232_settings_changed(void);
int bmcoco_rs232_enabled(void);
void bmcoco_rs232_frame(void);
/* Its 6551 on the cartridge bus (cartbus.c), and the bus wrapped again. */
uint8_t bmcoco_rs232_bus_read(uint16_t A, bool P2, bool R2, uint8_t D);
void bmcoco_rs232_bus_write(uint16_t A, bool P2, bool R2, uint8_t D);
void bmcoco_rs232_bus_reset(void);
void bmcoco_rs232_bus_changed(void);

/* cartbus.c: the RS-232 Pak and the activity light beside the cartridge
   plugged in, put in (or taken out) once a frame; the cartridge, while it
   is wrapped. */
struct cart;
void cartbus_frame(void);
struct cart *cartbus_cart(void);
unsigned cartbus_generation(void);

/* becker.c: sends what the CoCo wrote to the Becker port, once a frame. */
void bmcoco_becker_frame(void);

/* menu.c */
void bmcoco_menu(void);
/* Starts following XRoar's state; from the user interface module. */
void bmcoco_menu_attach(void);
/* Ejects the media on a USB stick pulled out; called once a second. */
void bmcoco_check_usb_sticks(void);

#endif /* BMCOCO_PORT_H_ */
