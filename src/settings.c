//
// settings.c
//
// BMCoco - A bare metal Tandy Color Computer emulator for Raspberry Pi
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
// See settings.h. The key=value lines are read as before profiles, in
// src/options.cpp (from BMA800XL).
//

#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "profiles/profiles.h"
#include "sdcard/sd_fs.h"

#define SETTINGS_MAX 96
#define SETTING_NAME_MAX 48
#define SETTING_VALUE_MAX 256
// Largest settings file read.
#define SETTINGS_FILE_MAX 65536

#define MAIN_PATH "/" SETTINGS_FILE

static const char header[] =
    "# BMCoco settings, written by its menu (F12).\r\n"
    "# These win over the same options in cmdline.txt.\r\n";

static struct {
  char name[SETTING_NAME_MAX];
  char value[SETTING_VALUE_MAX];
} settings[SETTINGS_MAX];
static int n_settings;
// A shared setting changed since /bmcoco.cfg was written (only looked at
// while a profile other than Main runs).
static int shared_changed;

static const char *const profile_files[] = {SETTINGS_FILE, NULL};
static const ProfilesConfig profiles_config = {profile_files};

// What belongs to the Pi and where it is, not to a CoCo setup.
static const char *const shared[] = {
    "network", "webui", "webui_pin", "timezone", "enable_logging",
    "task_time_us", "video_driver", "resolution", "scale", "crt_gpu",
    "crt_gpu_test", "audio_out", "audio_buffer_ms", "gpio_joysticks", "splash",
    NULL,
};

int settings_shared(const char *name) {
  for (const char *const *s = shared; *s != NULL; s++) {
    if (strcmp(*s, name) == 0) return 1;
  }
  return 0;
}

static int find(const char *name) {
  for (int i = 0; i < n_settings; i++) {
    if (strcmp(settings[i].name, name) == 0) return i;
  }
  return -1;
}

const char *settings_get(const char *name) {
  int i = find(name);
  return i >= 0 ? settings[i].value : NULL;
}

int settings_set(const char *name, const char *value) {
  if (strlen(name) >= SETTING_NAME_MAX || strlen(value) >= SETTING_VALUE_MAX) {
    return 0;
  }
  int i = find(name);
  if (i < 0) {
    if (n_settings >= SETTINGS_MAX) return 0;
    i = n_settings++;
    strcpy(settings[i].name, name);
  } else if (strcmp(settings[i].value, value) == 0) {
    return 1;
  }
  strcpy(settings[i].value, value);
  if (settings_shared(name)) shared_changed = 1;
  return 1;
}

static int is_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static char *trim(char *s) {
  while (is_space(*s)) s++;
  char *end = s + strlen(s);
  while (end > s && is_space(end[-1])) *--end = '\0';
  return s;
}

// The key of a line, cut out of a copy in BUF, with its value in *VALUE;
// NULL for a comment or anything else.
static char *split(char *buf, char **value) {
  char *key = trim(buf);
  char *equals = strchr(key, '=');
  if (*key == '#' || equals == NULL) return NULL;
  *equals = '\0';
  *value = trim(equals + 1);
  return trim(key);
}

// A whole file, to be freed, or NULL.
static char *read_all(const char *path) {
  uint32_t size;
  int is_dir;
  if (sd_stat(path, &size, &is_dir) != SD_OK || is_dir ||
      size >= SETTINGS_FILE_MAX) {
    return NULL;
  }
  char *text = malloc(size + 1);
  if (text != NULL && sd_read_file(path, text, (int) size + 1) < 0) {
    free(text);
    text = NULL;
  }
  return text;
}

enum { LOAD_ALL, LOAD_SHARED, LOAD_OWN };

static void load(const char *path, int which) {
  char *text = read_all(path);
  char *line = text, *value;
  while (line != NULL) {
    char *next = strchr(line, '\n');
    if (next != NULL) *next++ = '\0';
    char *key = split(line, &value);
    if (key != NULL && *key != '\0' &&
        (which == LOAD_ALL || settings_shared(key) == (which == LOAD_SHARED))) {
      settings_set(key, value);
    }
    line = next;
  }
  free(text);
}

static void profile_path(const char *id, char *path, int size) {
  profiles_path(id, SETTINGS_FILE, path, size);
}

void settings_load(void) {
  profiles_boot_init(&profiles_config);
  n_settings = 0;
  if (profiles_running_is_main()) {
    load(MAIN_PATH, LOAD_ALL);
  } else {
    char path[PROFILES_MAX_PATH_LEN];
    load(MAIN_PATH, LOAD_SHARED);
    profile_path(profiles_running()->id, path, sizeof(path));
    load(path, LOAD_OWN);
  }
  shared_changed = 0;
}

// ---- Writing ----

typedef struct {
  char *text;
  int length;
  int size;
  int ok;
} Output;

static void out_add(Output *out, const char *text, int length) {
  if (!out->ok) return;
  if (out->length + length > out->size) {
    int size = (out->length + length) * 2;
    char *bigger = realloc(out->text, (size_t) size);
    if (bigger == NULL) {
      out->ok = 0;
      return;
    }
    out->text = bigger;
    out->size = size;
  }
  memcpy(out->text + out->length, text, (size_t) length);
  out->length += length;
}

static void out_settings(Output *out, int which) {
  char line[SETTING_NAME_MAX + SETTING_VALUE_MAX + 4];
  for (int i = 0; i < n_settings; i++) {
    if (which == LOAD_ALL ||
        settings_shared(settings[i].name) == (which == LOAD_SHARED)) {
      int n = snprintf(line, sizeof(line), "%s=%s\r\n", settings[i].name,
                       settings[i].value);
      out_add(out, line, n);
    }
  }
}

static int out_write(Output *out, const char *path) {
  int ok = out->ok && sd_write_file(path, out->text, out->length) == SD_OK;
  free(out->text);
  return ok;
}

// /bmcoco.cfg while another profile runs: Main's own lines and the comments
// as they are, then the shared settings.
static int save_shared(void) {
  Output out = {NULL, 0, 0, 1};
  uint32_t size;
  char *text = read_all(MAIN_PATH);
  if (text == NULL && sd_stat(MAIN_PATH, &size, NULL) == SD_OK) {
    return 0;  // there, but not read: writing it would lose Main's
  }
  if (text == NULL) out_add(&out, header, (int) strlen(header));
  for (const char *line = text; line != NULL && *line != '\0';) {
    const char *next = strchr(line, '\n');
    int length = next != NULL ? (int) (next + 1 - line) : (int) strlen(line);
    char *copy = malloc((size_t) length + 1), *value;
    if (copy == NULL) {
      out.ok = 0;
      break;
    }
    memcpy(copy, line, (size_t) length);
    copy[length] = '\0';
    const char *key = split(copy, &value);
    if (key == NULL || !settings_shared(key)) {
      out_add(&out, line, length);
      if (next == NULL) out_add(&out, "\r\n", 2);
    }
    free(copy);
    line = next != NULL ? next + 1 : NULL;
  }
  free(text);
  out_settings(&out, LOAD_SHARED);
  return out_write(&out, MAIN_PATH);
}

static int save_own(const char *path) {
  Output out = {NULL, 0, 0, 1};
  out_add(&out, header, (int) strlen(header));
  out_settings(&out, LOAD_OWN);
  return out_write(&out, path);
}

int settings_save(void) {
  char path[PROFILES_MAX_PATH_LEN];
  if (profiles_running_is_main()) {
    Output out = {NULL, 0, 0, 1};
    out_add(&out, header, (int) strlen(header));
    out_settings(&out, LOAD_ALL);
    return out_write(&out, MAIN_PATH);
  }
  if (shared_changed) {
    if (!save_shared()) return 0;
    shared_changed = 0;
  }
  profile_path(profiles_running()->id, path, sizeof(path));
  return save_own(path);
}

int settings_save_to_profile(const char *id) {
  char path[PROFILES_MAX_PATH_LEN];
  profile_path(id, path, sizeof(path));
  return save_own(path);
}
