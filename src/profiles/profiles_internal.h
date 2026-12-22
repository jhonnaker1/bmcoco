//
// profiles_internal.h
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
// Modified for BMA800XL from BMC64's src/profiles/profiles_internal.h:
// profile.txt holds only the name, active.txt only the profile; both get
// config_version; no Main file, machines, settings paths or summary; the
// settings files from start-up.
//
// Modified for BMCoco: its names.
//

#ifndef BMCOCO_PROFILES_INTERNAL_H
#define BMCOCO_PROFILES_INTERNAL_H

// Shared between the files in src/profiles and their tests only.

#include "profiles.h"

#define PROFILES_ACTIVE_FILE PROFILES_DIR "/active.txt"

// The format of active.txt and profile.txt, written as their first line.
#define PROFILES_VERSION_KEY "config_version"
#define PROFILES_CONFIG_VERSION 1

// Profile files are small; this is the most that is read of one.
#define PROFILES_MAX_FILE_LEN 2048

// ---- key=value files (profile_kv.c) ----

typedef void (*pkv_cb)(void *ctx, const char *key, const char *value);

// Calls cb for each key=value line. Changes text.
void pkv_parse(char *text, pkv_cb cb, void *ctx);

// Appends "key=value\n" to buf (holding *len bytes). Nothing is written for
// an empty value. Returns -1 if it doesn't fit.
int pkv_append(char *buf, int size, int *len, const char *key,
               const char *value);

// Starts buf with "config_version=1\n".
int pkv_start(char *buf, int size, int *len);

// Copies a value, cut to fit and kept on one line.
void pkv_copy(char *out, int out_size, const char *value);

// ---- profile.txt (profile_store.c) ----

typedef struct {
   ProfileInfo info;
} ProfileFile;

// Fills pf from profile.txt text (changes text). Returns 0 if the profile is
// valid: it has a name.
int profile_file_parse(char *text, ProfileFile *pf);

// Writes pf as profile.txt text. Returns the length, or -1 if it won't fit.
int profile_file_format(const ProfileFile *pf, char *buf, int size);

int profile_file_read(const char *id, ProfileFile *pf);
int profile_file_write(const char *id, const ProfileFile *pf);

// ---- active.txt (profile_store.c) ----

typedef struct {
   char profile[PROFILES_MAX_ID_LEN + 1];
   // A value that isn't a profile id (e.g. a typo), cut to fit; "" if none.
   char bad_profile[PROFILES_MAX_ID_LEN + 1];
} ActiveFile;

// Empties af: Main.
void active_file_clear(ActiveFile *af);

// Fills af from active.txt text (changes text). A missing or invalid id
// becomes "main"; an invalid one is also kept in bad_profile so start-up
// can say so.
void active_file_parse(char *text, ActiveFile *af);

// Returns -1, with af set to Main, if there is no active.txt.
int active_file_read(ActiveFile *af);
int active_file_write(const ActiveFile *af);

// ---- Ids (profile_store.c) ----

// 1 for a valid profile id: 1 to 32 lowercase letters, digits and '-'.
int profiles_id_valid(const char *id);

// Makes an unused id from a name: lowercase letters and digits, anything
// else becomes '-', -2, -3, ... added if taken; "main" is reserved.
int profiles_make_id(const char *name, char *out, int out_size);

// ---- State (profile_store.c / profile_boot.c) ----

const ProfileInfo *profiles_main_info(void);

// The settings files from start-up, ending with NULL; none before it.
const char *const *profiles_files(void);

// Updates the running profile's name after a rename.
void profiles_running_renamed(const char *name);

#endif
