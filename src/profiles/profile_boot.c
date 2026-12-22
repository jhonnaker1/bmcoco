//
// profile_boot.c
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
// Modified for BMA800XL from BMC64's src/profiles/profile_boot.c: only
// which profile runs, from the settings files given at start-up; no
// machines, Start once, Main file, startup disks, autostart or VICE and
// settings paths; one-line messages.
//
// Modified for BMCoco: its names.
//

#include "profiles_internal.h"

#include <stdio.h>
#include <string.h>

// Start-up: which profile runs.

static const char *const no_files[] = {NULL};

static const char *const *files = no_files;
static ProfileFile running;
static int running_is_main = 1;
// active.txt was there at start-up.
static int in_use;
static char boot_message[128];

static void start_main(void) {
   running_is_main = 1;
   memset(&running, 0, sizeof(running));
   running.info = *profiles_main_info();
}

// Picks the profile active.txt asks for, or Main with a message.
static void start_from_active(const ActiveFile *a) {
   if (a->bad_profile[0]) {
      // A typo in profile=: Main starts.
      snprintf(boot_message, sizeof(boot_message),
               "profile=%s in active.txt isn't a profile id: started Main",
               a->bad_profile);
      return;
   }
   if (strcmp(a->profile, PROFILES_MAIN_ID) == 0) {
      return;
   }

   ProfileFile pf;
   if (profile_file_read(a->profile, &pf) != PROFILES_OK) {
      snprintf(boot_message, sizeof(boot_message),
               "Can't read profile %s: started Main", a->profile);
      return;
   }
   running = pf;
   running_is_main = 0;
}

void profiles_boot_init(const ProfilesConfig *config) {
   files = config != NULL && config->files != NULL ? config->files : no_files;
   start_main();
   in_use = 0;
   boot_message[0] = '\0';

   // With no profiles this is the only file access.
   ActiveFile af;
   if (active_file_read(&af) != PROFILES_OK) {
      return;
   }
   in_use = 1;
   start_from_active(&af);
}

const char *profiles_boot_message(void) {
   return boot_message;
}

const char *const *profiles_files(void) {
   return files;
}

const ProfileInfo *profiles_running(void) {
   return &running.info;
}

int profiles_running_is_main(void) {
   return running_is_main;
}

int profiles_in_use(void) {
   return in_use;
}

void profiles_running_renamed(const char *name) {
   pkv_copy(running.info.name, sizeof(running.info.name), name);
}
