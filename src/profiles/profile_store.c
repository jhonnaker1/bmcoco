//
// profile_store.c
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
// Modified for BMA800XL from BMC64's src/profiles/profile_store.c:
// profile.txt holds only the name and active.txt only the profile, each
// after config_version; Main's files are in the root of the card; no Main
// file, machines, Start once or settings paths; profiles_read_value();
// any profile can be renamed; delete removes the settings files given at
// start-up and makes Main the power-on profile in place of the deleted one.
//
// Modified for BMCoco: its names.
//

#include "profiles_internal.h"
#include "../sdcard/sd_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Profile files on the SD card: /profiles/active.txt, profile.txt, the
// profile list, and creating, renaming and deleting profiles.

// Most profiles listed; more are ignored.
#define PROFILES_MAX_LISTED 256

// Largest settings file profiles_read_value() reads.
#define PROFILES_MAX_SETTINGS_LEN 65536

static const ProfileInfo main_info = {PROFILES_MAIN_ID, "Main"};

const ProfileInfo *profiles_main_info(void) {
   return &main_info;
}

void profiles_path(const char *id, const char *file, char *out, int out_size) {
   if (strcmp(id, PROFILES_MAIN_ID) == 0) {
      snprintf(out, (size_t)out_size, "/%s", file);
   } else {
      snprintf(out, (size_t)out_size, "%s/%s/%s", PROFILES_DIR, id, file);
   }
}

// ---- One value from a settings file ----

typedef struct {
   const char *key;
   char *out;
   int out_size;
   int found;
} ValueSearch;

static void value_key(void *ctx, const char *key, const char *value) {
   ValueSearch *search = (ValueSearch *)ctx;
   // The last of a repeated key wins, as when the file is loaded.
   if (strcmp(key, search->key) == 0) {
      pkv_copy(search->out, search->out_size, value);
      search->found = 1;
   }
}

int profiles_read_value(const char *id, const char *file, const char *key,
                        char *out, int out_size) {
   char path[PROFILES_MAX_PATH_LEN];
   uint32_t size;
   int is_dir;
   out[0] = '\0';
   if (id == NULL || (strcmp(id, PROFILES_MAIN_ID) != 0 &&
                      !profiles_id_valid(id))) {
      return PROFILES_ERROR;
   }
   profiles_path(id, file, path, sizeof(path));
   if (sd_stat(path, &size, &is_dir) != SD_OK || is_dir ||
       size >= PROFILES_MAX_SETTINGS_LEN) {
      return PROFILES_ERROR;
   }
   char *text = malloc(size + 1);
   if (text == NULL) {
      return PROFILES_ERROR;
   }
   ValueSearch search = {key, out, out_size, 0};
   if (sd_read_file(path, text, (int)size + 1) >= 0) {
      pkv_parse(text, value_key, &search);
   }
   free(text);
   return search.found ? PROFILES_OK : PROFILES_ERROR;
}

// ---- Ids ----

int profiles_id_valid(const char *id) {
   if (id == NULL || id[0] == '\0' || strlen(id) > PROFILES_MAX_ID_LEN) {
      return 0;
   }
   for (const char *c = id; *c; c++) {
      if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') ||
            *c == '-')) {
         return 0;
      }
   }
   return 1;
}

static int id_used(const char *id) {
   char path[PROFILES_MAX_PATH_LEN];
   snprintf(path, sizeof(path), "%s/%s", PROFILES_DIR, id);
   return strcmp(id, PROFILES_MAIN_ID) == 0 || sd_stat(path, NULL, NULL) == 0;
}

int profiles_make_id(const char *name, char *out, int out_size) {
   char base[PROFILES_MAX_ID_LEN + 1];
   int length = 0;
   for (const char *c = name; *c && length < PROFILES_MAX_ID_LEN; c++) {
      char ch = *c;
      if (ch >= 'A' && ch <= 'Z') ch = ch - 'A' + 'a';
      if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
         base[length++] = ch;
      } else if (length > 0 && base[length - 1] != '-') {
         base[length++] = '-';
      }
   }
   while (length > 0 && base[length - 1] == '-') length--;
   base[length] = '\0';
   if (length == 0) {
      strcpy(base, "profile");
   }

   for (int number = 1; number < 1000; number++) {
      char candidate[PROFILES_MAX_ID_LEN + 1];
      if (number == 1) {
         snprintf(candidate, sizeof(candidate), "%s", base);
      } else {
         char suffix[8];
         int suffix_length = snprintf(suffix, sizeof(suffix), "-%d", number);
         int keep = (int)strlen(base);
         if (keep > PROFILES_MAX_ID_LEN - suffix_length) {
            keep = PROFILES_MAX_ID_LEN - suffix_length;
         }
         while (keep > 0 && base[keep - 1] == '-') keep--;
         snprintf(candidate, sizeof(candidate), "%.*s%s", keep, base, suffix);
      }
      if (!id_used(candidate)) {
         if ((int)strlen(candidate) >= out_size) return PROFILES_ERROR;
         strcpy(out, candidate);
         return PROFILES_OK;
      }
   }
   return PROFILES_ERROR;
}

// ---- profile.txt ----

static void profile_key(void *ctx, const char *key, const char *value) {
   ProfileFile *pf = (ProfileFile *)ctx;
   if (strcmp(key, "name") == 0) {
      pkv_copy(pf->info.name, sizeof(pf->info.name), value);
   }
   // Other keys (config_version among them) are ignored.
}

int profile_file_parse(char *text, ProfileFile *pf) {
   memset(pf, 0, sizeof(*pf));
   pkv_parse(text, profile_key, pf);
   return pf->info.name[0] ? PROFILES_OK : PROFILES_ERROR;
}

int profile_file_format(const ProfileFile *pf, char *buf, int size) {
   int len;
   int rc = pkv_start(buf, size, &len);
   rc |= pkv_append(buf, size, &len, "name", pf->info.name);
   return rc == 0 ? len : PROFILES_ERROR;
}

int profile_file_read(const char *id, ProfileFile *pf) {
   char path[PROFILES_MAX_PATH_LEN];
   char text[PROFILES_MAX_FILE_LEN];
   if (!profiles_id_valid(id) || strcmp(id, PROFILES_MAIN_ID) == 0) {
      return PROFILES_ERROR;
   }
   profiles_path(id, "profile.txt", path, sizeof(path));
   if (sd_read_file(path, text, sizeof(text)) < 0 ||
       profile_file_parse(text, pf) != PROFILES_OK) {
      return PROFILES_ERROR;
   }
   snprintf(pf->info.id, sizeof(pf->info.id), "%s", id);
   return PROFILES_OK;
}

int profile_file_write(const char *id, const ProfileFile *pf) {
   char path[PROFILES_MAX_PATH_LEN];
   char text[PROFILES_MAX_FILE_LEN];
   int len = profile_file_format(pf, text, sizeof(text));
   if (len < 0) {
      return PROFILES_ERROR;
   }
   profiles_path(id, "profile.txt", path, sizeof(path));
   return sd_write_file(path, text, len) == 0 ? PROFILES_OK : PROFILES_ERROR;
}

// ---- active.txt ----

static void active_key(void *ctx, const char *key, const char *value) {
   ActiveFile *af = (ActiveFile *)ctx;
   if (strcmp(key, "profile") != 0) {
      return;
   }
   if (profiles_id_valid(value)) {
      strcpy(af->profile, value);
      af->bad_profile[0] = '\0';
   } else if (value[0] != '\0') {
      // A typo, a name instead of an id, upper case...
      strcpy(af->profile, PROFILES_MAIN_ID);
      pkv_copy(af->bad_profile, sizeof(af->bad_profile), value);
   }
}

void active_file_clear(ActiveFile *af) {
   memset(af, 0, sizeof(*af));
   strcpy(af->profile, PROFILES_MAIN_ID);
}

void active_file_parse(char *text, ActiveFile *af) {
   active_file_clear(af);
   pkv_parse(text, active_key, af);
}

int active_file_read(ActiveFile *af) {
   char text[PROFILES_MAX_FILE_LEN];
   if (sd_read_file(PROFILES_ACTIVE_FILE, text, sizeof(text)) < 0) {
      active_file_clear(af);
      return PROFILES_ERROR;
   }
   active_file_parse(text, af);
   return PROFILES_OK;
}

int active_file_write(const ActiveFile *af) {
   char text[512];
   int len;
   if (pkv_start(text, sizeof(text), &len) != 0 ||
       pkv_append(text, sizeof(text), &len, "profile", af->profile) != 0 ||
       sd_mkdir(PROFILES_DIR) != 0) {
      return PROFILES_ERROR;
   }
   // Write a new file, then swap it in, so a power cut never leaves a
   // half-written active.txt (a missing one just means Main).
   const char *temp = PROFILES_DIR "/active.new";
   if (sd_write_file(temp, text, len) != 0) {
      return PROFILES_ERROR;
   }
   sd_unlink(PROFILES_ACTIVE_FILE);
   return sd_rename(temp, PROFILES_ACTIVE_FILE) == 0 ? PROFILES_OK
                                                     : PROFILES_ERROR;
}

// ---- The profile list ----

static ProfileInfo *list;
static int list_count;

static int compare_names(const void *a, const void *b) {
   const char *x = ((const ProfileInfo *)a)->name;
   const char *y = ((const ProfileInfo *)b)->name;
   for (;; x++, y++) {
      int cx = (*x >= 'A' && *x <= 'Z') ? *x - 'A' + 'a' : *x;
      int cy = (*y >= 'A' && *y <= 'Z') ? *y - 'A' + 'a' : *y;
      if (cx != cy || cx == 0) return cx - cy;
   }
}

static int add_listed(void *ctx, const char *name, int is_dir) {
   int *capacity = (int *)ctx;
   ProfileFile pf;
   if (!is_dir || strcmp(name, PROFILES_MAIN_ID) == 0 ||
       profile_file_read(name, &pf) != PROFILES_OK) {
      return 0;
   }
   if (list_count == *capacity) {
      if (*capacity >= PROFILES_MAX_LISTED) return 1;
      int bigger = *capacity * 2;
      ProfileInfo *grown = realloc(list, sizeof(ProfileInfo) * (size_t)bigger);
      if (grown == NULL) return 1;
      list = grown;
      *capacity = bigger;
   }
   list[list_count++] = pf.info;
   return 0;
}

int profiles_list_open(void) {
   profiles_list_close();
   int capacity = 16;
   list = malloc(sizeof(ProfileInfo) * (size_t)capacity);
   if (list == NULL) {
      // Main is always there, even without memory for the list.
      return 1;
   }
   list[0] = main_info;
   list_count = 1;
   sd_list(PROFILES_DIR, add_listed, &capacity);
   qsort(list + 1, (size_t)(list_count - 1), sizeof(ProfileInfo),
         compare_names);
   return list_count;
}

const ProfileInfo *profiles_list_at(int index) {
   if (list == NULL) {
      return index == 0 ? &main_info : NULL;
   }
   return index >= 0 && index < list_count ? &list[index] : NULL;
}

void profiles_list_close(void) {
   free(list);
   list = NULL;
   list_count = 0;
}

// ---- Actions ----

// A profile that can be started: Main, or a valid profile.
static int check_startable(const char *id) {
   if (id != NULL && strcmp(id, PROFILES_MAIN_ID) == 0) {
      return PROFILES_OK;
   }
   ProfileFile pf;
   return profile_file_read(id, &pf);
}

int profiles_switch_to(const char *id) {
   int rc = check_startable(id);
   if (rc != PROFILES_OK) {
      return rc;
   }
   ActiveFile af;
   active_file_clear(&af);
   strcpy(af.profile, id);
   return active_file_write(&af);
}

static void clean_name(const char *name, char *out, int out_size) {
   while (*name == ' ') name++;
   pkv_copy(out, out_size, name);
   int length = (int)strlen(out);
   while (length > 0 && out[length - 1] == ' ') out[--length] = '\0';
}

int profiles_create(const char *name, char *id_out, int id_size) {
   ProfileFile pf;
   memset(&pf, 0, sizeof(pf));
   clean_name(name, pf.info.name, sizeof(pf.info.name));
   if (pf.info.name[0] == '\0') {
      return PROFILES_ERROR;
   }

   char id[PROFILES_MAX_ID_LEN + 1];
   char folder[PROFILES_MAX_PATH_LEN];
   if (profiles_make_id(pf.info.name, id, sizeof(id)) != PROFILES_OK ||
       (int)strlen(id) >= id_size || sd_mkdir(PROFILES_DIR) != 0) {
      return PROFILES_ERROR;
   }
   snprintf(folder, sizeof(folder), "%s/%s", PROFILES_DIR, id);
   if (sd_mkdir(folder) != 0) {
      return PROFILES_ERROR;
   }
   if (profile_file_write(id, &pf) != PROFILES_OK) {
      sd_unlink(folder);
      return PROFILES_ERROR;
   }
   strcpy(id_out, id);
   return PROFILES_OK;
}

int profiles_rename(const char *id, const char *name) {
   ProfileFile pf;
   char clean[PROFILES_MAX_NAME_LEN + 1];
   clean_name(name, clean, sizeof(clean));
   if (id == NULL || strcmp(id, PROFILES_MAIN_ID) == 0 || clean[0] == '\0' ||
       profile_file_read(id, &pf) != PROFILES_OK) {
      return PROFILES_ERROR;
   }
   strcpy(pf.info.name, clean);
   if (profile_file_write(id, &pf) != PROFILES_OK) {
      return PROFILES_ERROR;
   }
   if (strcmp(id, profiles_running()->id) == 0) {
      profiles_running_renamed(clean);
   }
   return PROFILES_OK;
}

// Removes a file of a profile, and the copy the web UI's editor keeps of
// the previous version (<name>.bak).
static void remove_profile_file(const char *id, const char *file) {
   char path[PROFILES_MAX_PATH_LEN];
   char backup[PROFILES_MAX_PATH_LEN + 8];
   profiles_path(id, file, path, sizeof(path));
   snprintf(backup, sizeof(backup), "%s.bak", path);
   sd_unlink(path);
   sd_unlink(backup);
}

int profiles_delete(const char *id) {
   if (!profiles_id_valid(id) || strcmp(id, PROFILES_MAIN_ID) == 0 ||
       strcmp(id, profiles_running()->id) == 0) {
      return PROFILES_ERROR;
   }
   ProfileFile pf;
   if (profile_file_read(id, &pf) != PROFILES_OK) {
      return PROFILES_ERROR;
   }
   ActiveFile af;
   if (active_file_read(&af) == PROFILES_OK && strcmp(af.profile, id) == 0) {
      active_file_clear(&af);
      if (active_file_write(&af) != PROFILES_OK) {
         return PROFILES_ERROR;
      }
   }
   for (const char *const *file = profiles_files(); *file != NULL; file++) {
      remove_profile_file(id, *file);
   }
   remove_profile_file(id, "profile.txt");
   // Only removes the folder if nothing else is in it: a user's own files
   // in there are never deleted.
   char folder[PROFILES_MAX_PATH_LEN];
   snprintf(folder, sizeof(folder), "%s/%s", PROFILES_DIR, id);
   return sd_unlink(folder) == 0 ? PROFILES_OK : PROFILES_ERROR;
}
