//
// profiles.h
//
// BMC64 - A bare metal Commodore emulator for Raspberry Pi
// Copyright (C) 2026 aminch <https://github.com/aminch>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// Modified for BMA800XL from BMC64's src/profiles/profiles.h: no machines,
// Start once, categories, descriptions, startup disks, autostart or
// summary; a profile's settings files are given at start-up; Main's files
// are the ones in the root of the card; profiles_read_value() and
// profiles_rename() of any profile; config_version in active.txt and
// profile.txt.
//
// Modified for BMCoco: its names (the one settings file is bmcoco.cfg).
//

#ifndef BMCOCO_PROFILES_H
#define BMCOCO_PROFILES_H

// Profiles: complete, saved setups that can be switched to from the menu.
// A profile is a folder, /profiles/<id>/, holding profile.txt (its name)
// and its own copy of each settings file; Main, always there, uses the
// settings files in the root of the card. /profiles/active.txt says which
// profile runs.
//
// This is the core logic only: the profile files and start-up. It doesn't
// depend on Circle or the emulator, so it can be tested on the PC
// (tools/profiles_test). File access goes through src/sdcard/sd_fs.h, and
// paths are absolute on the card ("/profiles/geos/profile.txt").
//
// Nothing here runs per frame, and with no profiles nothing is read or
// written at boot beyond one attempt to open /profiles/active.txt. Nothing
// is written to the card during boot.

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILES_MAIN_ID "main"
#define PROFILES_DIR "/profiles"

#define PROFILES_MAX_ID_LEN 32
#define PROFILES_MAX_NAME_LEN 32
#define PROFILES_MAX_PATH_LEN 256

typedef enum {
   PROFILES_OK = 0,
   PROFILES_ERROR = -1,
} ProfilesResult;

typedef struct {
   char id[PROFILES_MAX_ID_LEN + 1];
   char name[PROFILES_MAX_NAME_LEN + 1];
} ProfileInfo;

typedef struct {
   // The settings files each profile has its own copy of, e.g.
   // { "bmcoco.cfg", NULL }.
   const char *const *files;
} ProfilesConfig;

// ---- Start-up (profile_boot.c) ----

// Called once, before any settings are read. config must stay valid while
// the program runs. Decides which profile runs; any problem falls back to
// Main with a message (profiles_boot_message).
void profiles_boot_init(const ProfilesConfig *config);

// A message for the user about how start-up went, or "".
const char *profiles_boot_message(void);

// ---- The running profile (profile_boot.c) ----

const ProfileInfo *profiles_running(void);
int profiles_running_is_main(void);

// 1 if profiles are in use: /profiles/active.txt was there at start-up.
int profiles_in_use(void);

// ---- A profile's files (profile_store.c) ----

// The path of a profile's file: /profiles/<id>/<file>, or /<file> for
// Main.
void profiles_path(const char *id, const char *file, char *out, int out_size);

// The value of KEY in a profile's file (key=value lines), or "" when the
// file or the key isn't there (PROFILES_ERROR).
int profiles_read_value(const char *id, const char *file, const char *key,
                        char *out, int out_size);

// ---- The profile list (profile_store.c) ----
// Only read when asked for, and freed again afterwards, so it costs nothing
// at boot. Main is always entry 0; the rest are sorted by name.

int profiles_list_open(void);
const ProfileInfo *profiles_list_at(int index);
void profiles_list_close(void);

// ---- Profile actions (profile_store.c) ----

// Updates /profiles/active.txt; the caller then restarts.
int profiles_switch_to(const char *id);

// Creates a profile with only its profile.txt and returns its id. The
// caller then saves the settings files into it.
int profiles_create(const char *name, char *id_out, int id_size);

// Changes a profile's name (not Main's); its id stays.
int profiles_rename(const char *id, const char *name);

// Deletes a profile's own files and its folder: not Main, not the running
// profile. Deleting the power-on profile makes Main the power-on profile.
int profiles_delete(const char *id);

#ifdef __cplusplus
}
#endif

#endif
