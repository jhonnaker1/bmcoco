/*
 * profile_summary.h - what a profile sets up, from its bmcoco.cfg.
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
 * Source: BMA800XL's src/port/profile_summary.h.
 *
 * Modified for BMCoco: a CoCo setup.
 */

#ifndef BMCOCO_PROFILE_SUMMARY_H
#define BMCOCO_PROFILE_SUMMARY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Texts are "" when the profile doesn't set them. */
typedef struct {
	char machine[64];
	char memory[16];
	char cartridge[64];
	char hard_disk[2][64];     /* file names, without the folder */
	char drivewire[64];        /* the server, or the first disk of BMCoco's own */
	char keyboard[16];
	char rotation[16];
	char autostart[64];
} ProfileSummary;

/* Reads profile ID's ("main" for Main) settings file. */
void bmcoco_profile_summary(const char *id, ProfileSummary *s);

#ifdef __cplusplus
}
#endif

#endif
