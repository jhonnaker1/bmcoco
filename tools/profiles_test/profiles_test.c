//
// profiles_test.c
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
// Modified for BMA800XL from BMC64's tools/profiles_test/profiles_test.c:
// the tests for what src/profiles keeps (key=value files, profile.txt and
// active.txt with config_version, ids, start-up, the list, switching,
// creating, renaming and deleting), plus Main's files in the root,
// profiles_read_value() and deleting the power-on profile; no machines,
// Start once, autostart, startup disks or summary.
//
// Modified for BMCoco: its settings file, bmcoco.cfg; the tests of
// src/settings.c, which keeps a profile's own settings and the shared ones.
//
// Profile files are created in a temporary folder that stands in for the SD
// card (tools/sdcard/sd_fs_posix.c, given the folder in SD_TEST_ROOT).
//

#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE  // mkdtemp on a Mac

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../src/sdcard/sd_fs.h"
#include "../../src/settings.h"
#include "profiles_internal.h"

// The temporary folder standing in for the SD card.
static char card_root[512];

static int failures;

// Settings files as given at start-up. BMCoco has only bmcoco.cfg; the core
// takes any number.
static const char *const test_files[] = {"bmcoco.cfg", "extra.cfg", NULL};
static const ProfilesConfig test_config = {test_files};

#define CHECK(expr)                                                         \
   do {                                                                     \
      if (!(expr)) {                                                        \
         fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #expr); \
         failures++;                                                        \
      }                                                                     \
   } while (0)

#define CHECK_STR(actual, expected)                                         \
   do {                                                                     \
      const char *a_ = (actual);                                            \
      const char *e_ = (expected);                                          \
      if (a_ == NULL || strcmp(a_, e_) != 0) {                              \
         fprintf(stderr, "%s:%d: FAILED: %s is \"%s\", expected \"%s\"\n",  \
                 __FILE__, __LINE__, #actual, a_ ? a_ : "(null)", e_);      \
         failures++;                                                        \
      }                                                                     \
   } while (0)

// ---- Test card ----

static void remove_tree(const char *path) {
   DIR *dir = opendir(path);
   if (dir != NULL) {
      struct dirent *entry;
      while ((entry = readdir(dir)) != NULL) {
         if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
         }
         char child[1024];
         snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
         remove_tree(child);
      }
      closedir(dir);
      rmdir(path);
   } else {
      unlink(path);
   }
}

// Empties the test card.
static void fresh_card(void) {
   DIR *dir = opendir(card_root);
   if (dir != NULL) {
      struct dirent *entry;
      while ((entry = readdir(dir)) != NULL) {
         if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
         }
         char child[1024];
         snprintf(child, sizeof(child), "%s/%s", card_root, entry->d_name);
         remove_tree(child);
      }
      closedir(dir);
   }
}

static void write_file(const char *path, const char *text) {
   char dir[256];
   snprintf(dir, sizeof(dir), "%s", path);
   char *slash = strrchr(dir, '/');
   if (slash && slash != dir) {
      *slash = '\0';
      // Make the parent folders.
      for (char *c = dir + 1; *c; c++) {
         if (*c == '/') {
            *c = '\0';
            sd_mkdir(dir);
            *c = '/';
         }
      }
      sd_mkdir(dir);
   }
   CHECK(sd_write_file(path, text, (int)strlen(text)) == 0);
}

static const char *read_file(const char *path) {
   static char text[4096];
   if (sd_read_file(path, text, sizeof(text)) < 0) {
      return NULL;
   }
   return text;
}

static int exists(const char *path) {
   return sd_stat(path, NULL, NULL) == 0;
}

static void make_profile(const char *id, const char *text) {
   char path[256];
   snprintf(path, sizeof(path), "/profiles/%s/profile.txt", id);
   write_file(path, text);
}

// ---- key=value parser ----

typedef struct {
   int count;
   char keys[16][64];
   char values[16][256];
} Collected;

static void collect(void *ctx, const char *key, const char *value) {
   Collected *c = (Collected *)ctx;
   if (c->count < 16) {
      snprintf(c->keys[c->count], sizeof(c->keys[0]), "%s", key);
      snprintf(c->values[c->count], sizeof(c->values[0]), "%s", value);
      c->count++;
   }
}

static Collected parse(const char *text) {
   char copy[1024];
   Collected c;
   memset(&c, 0, sizeof(c));
   snprintf(copy, sizeof(copy), "%s", text);
   pkv_parse(copy, collect, &c);
   return c;
}

static void test_kv_parse(void) {
   Collected c = parse("name=GEOS\nconfig_version=1\n");
   CHECK(c.count == 2);
   CHECK_STR(c.keys[0], "name");
   CHECK_STR(c.values[0], "GEOS");
   CHECK_STR(c.keys[1], "config_version");
   CHECK_STR(c.values[1], "1");

   // Spaces around keys and values are ignored, spaces inside values kept.
   c = parse("  name =  My Game  \n\tpbi\t=\tmio and more\t\n");
   CHECK(c.count == 2);
   CHECK_STR(c.keys[0], "name");
   CHECK_STR(c.values[0], "My Game");
   CHECK_STR(c.values[1], "mio and more");

   // Windows line endings.
   c = parse("name=GEOS\r\ntv=pal\r\n");
   CHECK(c.count == 2);
   CHECK_STR(c.values[0], "GEOS");
   CHECK_STR(c.values[1], "pal");

   // Comment lines, blank lines, and lines without '=' are skipped.
   c = parse("# a comment\n\n   \n  # indented comment\nno equals here\nname=x\n");
   CHECK(c.count == 1);
   CHECK_STR(c.keys[0], "name");

   // '#' only starts a comment at the start of a line.
   c = parse("name=Game #2\n");
   CHECK(c.count == 1);
   CHECK_STR(c.values[0], "Game #2");

   // Only the first '=' splits.
   c = parse("joy1_input=a=b=c\n");
   CHECK(c.count == 1);
   CHECK_STR(c.values[0], "a=b=c");

   // An empty key is skipped; an empty value is passed on.
   c = parse("=value\nname=\n");
   CHECK(c.count == 1);
   CHECK_STR(c.keys[0], "name");
   CHECK_STR(c.values[0], "");

   // No newline at the end.
   c = parse("name=last");
   CHECK(c.count == 1);
   CHECK_STR(c.values[0], "last");

   // Nothing at all.
   c = parse("");
   CHECK(c.count == 0);
}

static void test_kv_append(void) {
   char buf[64];
   int len = 0;
   buf[0] = '\0';
   CHECK(pkv_append(buf, sizeof(buf), &len, "name", "GEOS") == 0);
   CHECK(pkv_append(buf, sizeof(buf), &len, "empty", "") == 0);
   CHECK(pkv_append(buf, sizeof(buf), &len, "none", NULL) == 0);
   CHECK_STR(buf, "name=GEOS\n");
   CHECK(len == (int)strlen(buf));

   // Values never span lines.
   CHECK(pkv_append(buf, sizeof(buf), &len, "d", "a\nb\rc") == 0);
   CHECK_STR(buf, "name=GEOS\nd=a b c\n");

   // What doesn't fit isn't written.
   int before = len;
   CHECK(pkv_append(buf, sizeof(buf), &len, "long",
                    "0123456789012345678901234567890123456789") == -1);
   CHECK(len == before);
   CHECK_STR(buf, "name=GEOS\nd=a b c\n");

   // pkv_start() starts again with the version.
   CHECK(pkv_start(buf, sizeof(buf), &len) == 0);
   CHECK_STR(buf, "config_version=1\n");
   CHECK(len == (int)strlen(buf));

   char out[8];
   pkv_copy(out, sizeof(out), "abcdefghij");
   CHECK_STR(out, "abcdefg");
   pkv_copy(out, sizeof(out), "a\nb");
   CHECK_STR(out, "a b");
}

// ---- profile.txt ----

static void test_profile_parse(void) {
   char text[1024];
   ProfileFile pf;

   snprintf(text, sizeof(text),
            "# SpartaDOS\n"
            "config_version=1\n"
            "name=SpartaDOS + MIO\n"
            "unknown=ignored\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_OK);
   CHECK_STR(pf.info.name, "SpartaDOS + MIO");

   // A name is required.
   snprintf(text, sizeof(text), "config_version=1\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_ERROR);
   snprintf(text, sizeof(text), "name=\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_ERROR);
   snprintf(text, sizeof(text), "%s", "");
   CHECK(profile_file_parse(text, &pf) == PROFILES_ERROR);

   // A file without config_version, or from a newer release, still reads.
   snprintf(text, sizeof(text), "name=Old\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_OK);
   snprintf(text, sizeof(text), "config_version=9\nname=New\nmore=x\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_OK);
   CHECK_STR(pf.info.name, "New");

   // A long name is cut to 32 characters.
   snprintf(text, sizeof(text),
            "name=0123456789012345678901234567890123456789\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_OK);
   CHECK(strlen(pf.info.name) == PROFILES_MAX_NAME_LEN);

   // The last of a repeated key wins.
   snprintf(text, sizeof(text), "name=first\nname=second\n");
   profile_file_parse(text, &pf);
   CHECK_STR(pf.info.name, "second");

   // Windows line endings.
   snprintf(text, sizeof(text), "config_version=1\r\nname=Win\r\n");
   CHECK(profile_file_parse(text, &pf) == PROFILES_OK);
   CHECK_STR(pf.info.name, "Win");
}

static void test_profile_format(void) {
   ProfileFile pf;
   memset(&pf, 0, sizeof(pf));
   strcpy(pf.info.name, "Elite");
   char text[PROFILES_MAX_FILE_LEN];

   CHECK(profile_file_format(&pf, text, sizeof(text)) > 0);
   CHECK_STR(text, "config_version=1\nname=Elite\n");

   // Writing and reading back gives the same profile.
   ProfileFile back;
   CHECK(profile_file_parse(text, &back) == PROFILES_OK);
   CHECK_STR(back.info.name, pf.info.name);

   // A buffer that's too small is an error, not a cut-off file.
   CHECK(profile_file_format(&pf, text, 20) == PROFILES_ERROR);
}

// ---- active.txt ----

static void test_active_parse(void) {
   char text[256];
   ActiveFile af;

   snprintf(text, sizeof(text), "%s", "");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "main");

   snprintf(text, sizeof(text), "config_version=1\nprofile=geos\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "geos");

   snprintf(text, sizeof(text), "# comment\r\nprofile=geos\r\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "geos");

   // Invalid ids are ignored: no paths, upper case or long names.
   snprintf(text, sizeof(text), "profile=../system\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "main");
   snprintf(text, sizeof(text), "profile=GEOS\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "main");
   snprintf(text, sizeof(text), "profile=%s\n",
            "a23456789012345678901234567890123");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "main");
   snprintf(text, sizeof(text), "profile=\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "main");
   CHECK_STR(af.bad_profile, "");

   // Invalid values are kept, so start-up can say what was wrong.
   snprintf(text, sizeof(text), "profile=My Game\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "main");
   CHECK_STR(af.bad_profile, "My Game");

   // Keys from BMC64's active.txt are ignored.
   snprintf(text, sizeof(text), "profile=geos\nonce=elite\nmain_machine=C64\n");
   active_file_parse(text, &af);
   CHECK_STR(af.profile, "geos");
}

// ---- Ids ----

static void test_ids(void) {
   CHECK(profiles_id_valid("geos"));
   CHECK(profiles_id_valid("sparta-mio-130xe"));
   CHECK(profiles_id_valid("a2345678901234567890123456789012"));
   CHECK(!profiles_id_valid("a23456789012345678901234567890123"));
   CHECK(!profiles_id_valid(""));
   CHECK(!profiles_id_valid(NULL));
   CHECK(!profiles_id_valid("GEOS"));
   CHECK(!profiles_id_valid("my game"));
   CHECK(!profiles_id_valid("../x"));
   CHECK(!profiles_id_valid("a/b"));

   fresh_card();
   char id[PROFILES_MAX_ID_LEN + 1];
   CHECK(profiles_make_id("SpartaDOS + MIO", id, sizeof(id)) == PROFILES_OK);
   CHECK_STR(id, "spartados-mio");
   profiles_make_id("  Elite!! ", id, sizeof(id));
   CHECK_STR(id, "elite");
   profiles_make_id("Stock 800XL", id, sizeof(id));
   CHECK_STR(id, "stock-800xl");
   profiles_make_id("Über Spiel", id, sizeof(id));
   CHECK_STR(id, "ber-spiel");
   profiles_make_id("", id, sizeof(id));
   CHECK_STR(id, "profile");
   profiles_make_id("!!!", id, sizeof(id));
   CHECK_STR(id, "profile");
   // "main" is reserved.
   profiles_make_id("Main", id, sizeof(id));
   CHECK_STR(id, "main-2");

   // Ids in use get -2, -3, ...
   make_profile("elite", "name=Elite\n");
   profiles_make_id("Elite", id, sizeof(id));
   CHECK_STR(id, "elite-2");
   make_profile("elite-2", "name=Elite\n");
   profiles_make_id("ELITE", id, sizeof(id));
   CHECK_STR(id, "elite-3");

   // Up to 32 characters, including the -2.
   const char *long_name = "A very long profile name for testing ids";
   profiles_make_id(long_name, id, sizeof(id));
   CHECK_STR(id, "a-very-long-profile-name-for-tes");
   make_profile(id, "name=x\n");
   profiles_make_id(long_name, id, sizeof(id));
   CHECK_STR(id, "a-very-long-profile-name-for-t-2");
   CHECK(strlen(id) == PROFILES_MAX_ID_LEN);
}

// ---- Start-up and the running profile ----

static void test_no_profiles(void) {
   fresh_card();
   profiles_boot_init(&test_config);
   // Main, and nothing created on the card.
   CHECK(profiles_running_is_main());
   CHECK(!profiles_in_use());
   CHECK_STR(profiles_running()->id, "main");
   CHECK_STR(profiles_running()->name, "Main");
   CHECK_STR(profiles_boot_message(), "");
   CHECK(!exists("/profiles"));

   // Main is always in the list.
   CHECK(profiles_list_open() == 1);
   CHECK_STR(profiles_list_at(0)->id, "main");
   CHECK(profiles_list_at(1) == NULL);
   CHECK(profiles_list_at(-1) == NULL);
   profiles_list_close();

   // No settings files given: nothing breaks.
   profiles_boot_init(NULL);
   CHECK(profiles_running_is_main());
   CHECK(profiles_files()[0] == NULL);
}

static void test_boot_profile(void) {
   fresh_card();
   make_profile("geos", "config_version=1\nname=GEOS\n");
   write_file("/profiles/active.txt", "config_version=1\nprofile=geos\n");
   profiles_boot_init(&test_config);
   CHECK(!profiles_running_is_main());
   CHECK(profiles_in_use());
   CHECK_STR(profiles_running()->id, "geos");
   CHECK_STR(profiles_running()->name, "GEOS");
   CHECK_STR(profiles_boot_message(), "");
   CHECK_STR(profiles_files()[0], "bmcoco.cfg");
   CHECK_STR(profiles_files()[1], "extra.cfg");
   CHECK(profiles_files()[2] == NULL);

   // A missing or invalid profile starts Main, with a message.
   write_file("/profiles/active.txt", "profile=gone\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   CHECK(strstr(profiles_boot_message(), "gone") != NULL);
   make_profile("broken", "config_version=1\n");
   write_file("/profiles/active.txt", "profile=broken\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   CHECK(profiles_boot_message()[0] != '\0');
   // The message is one line.
   CHECK(strchr(profiles_boot_message(), '\n') == NULL);

   // A typo in profile= starts Main, with a message naming it.
   write_file("/profiles/active.txt", "profile=GEOS\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   CHECK(strstr(profiles_boot_message(), "profile=GEOS") != NULL);
   write_file("/profiles/active.txt", "profile=my game\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   CHECK(strstr(profiles_boot_message(), "my game") != NULL);

   // An empty value is just "not set": no message.
   write_file("/profiles/active.txt", "profile=\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   CHECK_STR(profiles_boot_message(), "");

   // profile=main is Main without a message, with profiles in use.
   write_file("/profiles/active.txt", "profile=main\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   CHECK(profiles_in_use());
   CHECK_STR(profiles_boot_message(), "");

   // Start-up writes nothing.
   CHECK_STR(read_file("/profiles/active.txt"), "profile=main\n");
}

static void test_switch_to(void) {
   fresh_card();
   make_profile("geos", "name=GEOS\n");
   profiles_boot_init(&test_config);

   CHECK(profiles_switch_to("geos") == PROFILES_OK);
   CHECK_STR(read_file("/profiles/active.txt"),
             "config_version=1\nprofile=geos\n");
   CHECK(!exists("/profiles/active.new"));
   // Other keys in active.txt aren't kept.
   write_file("/profiles/active.txt", "profile=geos\nonce=geos\n");
   CHECK(profiles_switch_to("main") == PROFILES_OK);
   CHECK_STR(read_file("/profiles/active.txt"),
             "config_version=1\nprofile=main\n");

   // Missing and invalid profiles aren't started.
   CHECK(profiles_switch_to("gone") == PROFILES_ERROR);
   CHECK(profiles_switch_to("../x") == PROFILES_ERROR);
   CHECK(profiles_switch_to(NULL) == PROFILES_ERROR);
   CHECK_STR(read_file("/profiles/active.txt"),
             "config_version=1\nprofile=main\n");
}

// ---- A profile's files ----

static void test_paths(void) {
   char path[PROFILES_MAX_PATH_LEN];
   profiles_path("main", "bmcoco.cfg", path, sizeof(path));
   CHECK_STR(path, "/bmcoco.cfg");
   profiles_path("geos", "extra.cfg", path, sizeof(path));
   CHECK_STR(path, "/profiles/geos/extra.cfg");
}

static void test_read_value(void) {
   fresh_card();
   char value[64];
   write_file("/extra.cfg", "Atari 800 Emulator, Version 5.2.0\n"
                               "MACHINE_TYPE=Atari XL/XE\nRAM_SIZE=64\n");
   make_profile("sparta", "name=Sparta\n");
   write_file("/profiles/sparta/bmcoco.cfg",
              "# BMCoco settings\r\nconfig_version=1\r\npbi=mio\r\n"
              "tv=pal\r\ntv=ntsc\r\n");

   // Main's files are the root's.
   CHECK(profiles_read_value("main", "extra.cfg", "RAM_SIZE", value,
                             sizeof(value)) == PROFILES_OK);
   CHECK_STR(value, "64");
   CHECK(profiles_read_value("main", "extra.cfg", "MACHINE_TYPE", value,
                             sizeof(value)) == PROFILES_OK);
   CHECK_STR(value, "Atari XL/XE");

   // The last of a repeated key wins.
   CHECK(profiles_read_value("sparta", "bmcoco.cfg", "tv", value,
                             sizeof(value)) == PROFILES_OK);
   CHECK_STR(value, "ntsc");
   CHECK(profiles_read_value("sparta", "bmcoco.cfg", "pbi", value,
                             sizeof(value)) == PROFILES_OK);
   CHECK_STR(value, "mio");

   // Keys match exactly.
   CHECK(profiles_read_value("main", "extra.cfg", "ram_size", value,
                             sizeof(value)) == PROFILES_ERROR);
   CHECK_STR(value, "");

   // A missing key, file, profile or bad id gives "".
   strcpy(value, "x");
   CHECK(profiles_read_value("sparta", "bmcoco.cfg", "basic", value,
                             sizeof(value)) == PROFILES_ERROR);
   CHECK_STR(value, "");
   strcpy(value, "x");
   CHECK(profiles_read_value("sparta", "extra.cfg", "RAM_SIZE", value,
                             sizeof(value)) == PROFILES_ERROR);
   CHECK_STR(value, "");
   CHECK(profiles_read_value("gone", "bmcoco.cfg", "tv", value,
                             sizeof(value)) == PROFILES_ERROR);
   CHECK(profiles_read_value("../x", "bmcoco.cfg", "tv", value,
                             sizeof(value)) == PROFILES_ERROR);
   CHECK(profiles_read_value(NULL, "bmcoco.cfg", "tv", value,
                             sizeof(value)) == PROFILES_ERROR);

   // A long value is cut to fit.
   char small[4];
   CHECK(profiles_read_value("main", "extra.cfg", "MACHINE_TYPE", small,
                             sizeof(small)) == PROFILES_OK);
   CHECK_STR(small, "Ata");
}

// ---- The list ----

static void test_list(void) {
   fresh_card();
   make_profile("zork", "name=zork\n");
   make_profile("elite", "config_version=1\nname=Elite\n");
   make_profile("sparta", "name=SpartaDOS\n");
   make_profile("broken", "config_version=1\n");
   make_profile("UPPER", "name=Bad id\n");
   make_profile("main", "name=Not Main\n");
   write_file("/profiles/notes.txt", "a file, not a profile\n");
   write_file("/profiles/active.txt", "profile=main\n");
   sd_mkdir("/profiles/empty");
   profiles_boot_init(&test_config);

   // Main first, then valid profiles sorted by name.
   CHECK(profiles_list_open() == 4);
   CHECK_STR(profiles_list_at(0)->id, "main");
   CHECK_STR(profiles_list_at(1)->id, "elite");
   CHECK_STR(profiles_list_at(2)->id, "sparta");
   CHECK_STR(profiles_list_at(3)->id, "zork");
   CHECK(profiles_list_at(4) == NULL);
   CHECK_STR(profiles_list_at(1)->name, "Elite");
   profiles_list_close();
   // Closing frees the list; Main is still there.
   CHECK_STR(profiles_list_at(0)->id, "main");
   CHECK(profiles_list_at(1) == NULL);
   profiles_list_close();

   // Lots of profiles.
   fresh_card();
   for (int i = 0; i < 40; i++) {
      char id[16];
      char text[64];
      snprintf(id, sizeof(id), "p%02d", i);
      snprintf(text, sizeof(text), "name=Profile %02d\n", i);
      make_profile(id, text);
   }
   CHECK(profiles_list_open() == 41);
   CHECK_STR(profiles_list_at(40)->id, "p39");
   profiles_list_close();
}

// ---- Create, rename, delete ----

static void test_create(void) {
   fresh_card();
   profiles_boot_init(&test_config);
   char id[PROFILES_MAX_ID_LEN + 1];
   CHECK(profiles_create("  My Sparta  ", id, sizeof(id)) == PROFILES_OK);
   CHECK_STR(id, "my-sparta");
   CHECK_STR(read_file("/profiles/my-sparta/profile.txt"),
             "config_version=1\nname=My Sparta\n");
   // Creating doesn't switch, or write the settings files.
   CHECK(!exists("/profiles/active.txt"));
   CHECK(!exists("/profiles/my-sparta/bmcoco.cfg"));

   CHECK(profiles_create("My Sparta", id, sizeof(id)) == PROFILES_OK);
   CHECK_STR(id, "my-sparta-2");
   CHECK(profiles_create("   ", id, sizeof(id)) == PROFILES_ERROR);
   CHECK(profiles_create("", id, sizeof(id)) == PROFILES_ERROR);

   // Names are cut to 32 characters.
   CHECK(profiles_create("0123456789012345678901234567890123456789", id,
                         sizeof(id)) == PROFILES_OK);
   ProfileFile pf;
   CHECK(profile_file_read(id, &pf) == PROFILES_OK);
   CHECK(strlen(pf.info.name) == PROFILES_MAX_NAME_LEN);
}

static void test_rename(void) {
   fresh_card();
   make_profile("geos", "name=GEOS\n");
   make_profile("elite", "name=Elite\n");
   write_file("/profiles/active.txt", "profile=geos\n");
   profiles_boot_init(&test_config);

   // Only the name changes; the id stays.
   CHECK(profiles_rename("geos", " GEOS 2.0 ") == PROFILES_OK);
   CHECK_STR(profiles_running()->name, "GEOS 2.0");
   CHECK_STR(profiles_running()->id, "geos");
   CHECK_STR(read_file("/profiles/geos/profile.txt"),
             "config_version=1\nname=GEOS 2.0\n");
   CHECK(!exists("/profiles/geos-2-0"));

   CHECK(profiles_rename("geos", "") == PROFILES_ERROR);
   CHECK(profiles_rename("geos", "  ") == PROFILES_ERROR);
   CHECK_STR(profiles_running()->name, "GEOS 2.0");

   // A profile that isn't running; the running one keeps its name.
   CHECK(profiles_rename("elite", "Elite (PAL)") == PROFILES_OK);
   ProfileFile pf;
   CHECK(profile_file_read("elite", &pf) == PROFILES_OK);
   CHECK_STR(pf.info.name, "Elite (PAL)");
   CHECK_STR(profiles_running()->name, "GEOS 2.0");

   // Main, missing and invalid ids can't be renamed.
   CHECK(profiles_rename("main", "Other") == PROFILES_ERROR);
   CHECK(profiles_rename("gone", "Other") == PROFILES_ERROR);
   CHECK(profiles_rename("../x", "Other") == PROFILES_ERROR);
   CHECK(profiles_rename(NULL, "Other") == PROFILES_ERROR);
}

static void test_delete(void) {
   fresh_card();
   make_profile("geos", "name=GEOS\n");
   make_profile("elite", "name=Elite\n");
   write_file("/profiles/elite/bmcoco.cfg", "tv=pal\n");
   write_file("/profiles/elite/extra.cfg", "RAM_SIZE=64\n");
   // Left by the web UI's editor.
   write_file("/profiles/elite/bmcoco.cfg.bak", "tv=ntsc\n");
   write_file("/profiles/elite/extra.cfg.bak", "RAM_SIZE=16\n");
   write_file("/profiles/elite/profile.txt.bak", "name=Old\n");
   write_file("/disks/elite.dsk", "disk image");
   write_file("/profiles/active.txt", "profile=geos\n");
   profiles_boot_init(&test_config);

   // Not Main, not the running profile, nothing invalid.
   CHECK(profiles_delete("main") == PROFILES_ERROR);
   CHECK(profiles_delete("geos") == PROFILES_ERROR);
   CHECK(exists("/profiles/geos/profile.txt"));
   CHECK(profiles_delete("../disks") == PROFILES_ERROR);
   CHECK(profiles_delete("") == PROFILES_ERROR);
   CHECK(profiles_delete(NULL) == PROFILES_ERROR);
   CHECK(profiles_delete("gone") == PROFILES_ERROR);

   // The profile's own files and folder go, nothing else.
   CHECK(profiles_delete("elite") == PROFILES_OK);
   CHECK(!exists("/profiles/elite"));
   CHECK(exists("/disks/elite.dsk"));
   CHECK(exists("/profiles/geos/profile.txt"));
   CHECK_STR(read_file("/profiles/active.txt"), "profile=geos\n");

   // A folder holding anything else is kept, with that file.
   make_profile("keep", "name=Keep\n");
   write_file("/profiles/keep/my-notes.txt", "mine");
   CHECK(profiles_delete("keep") == PROFILES_ERROR);
   CHECK(exists("/profiles/keep/my-notes.txt"));

   // The power-on profile, when it couldn't start and Main runs instead:
   // Main becomes the power-on profile.
   fresh_card();
   make_profile("geos", "name=GEOS\n");
   write_file("/profiles/active.txt", "profile=geos\n");
   profiles_boot_init(&test_config);
   CHECK(!profiles_running_is_main());
   CHECK(profiles_delete("geos") == PROFILES_ERROR);
   write_file("/profiles/geos/profile.txt", "config_version=1\n");
   profiles_boot_init(&test_config);
   CHECK(profiles_running_is_main());
   // Its profile.txt has no name now, so it isn't a profile to delete.
   CHECK(profiles_delete("geos") == PROFILES_ERROR);
   write_file("/profiles/geos/profile.txt", "name=GEOS\n");
   CHECK(profiles_delete("geos") == PROFILES_OK);
   CHECK_STR(read_file("/profiles/active.txt"),
             "config_version=1\nprofile=main\n");
}

// ---- The settings (src/settings.c) ----

#define HEADER                                                              \
   "# BMCoco settings, written by its menu (F12).\r\n"                      \
   "# These win over the same options in cmdline.txt.\r\n"

static void test_settings_main(void) {
   fresh_card();
   settings_load();
   CHECK(settings_get("machine") == NULL);
   CHECK(settings_set("machine", "coco3") == 1);
   CHECK(settings_set("network", "wlan") == 1);
   CHECK(settings_save() == 1);
   // One file, as before profiles, and no /profiles.
   CHECK_STR(read_file("/bmcoco.cfg"),
             HEADER "machine=coco3\r\nnetwork=wlan\r\n");
   CHECK(!exists("/profiles"));

   // Spaces, comments, a last line without an end, repeated keys.
   write_file("/bmcoco.cfg", "# x=1\n machine = dragon64 \r\nhd0=\n"
                             "nonsense\nvolume=3\nvolume=5");
   settings_load();
   CHECK_STR(settings_get("machine"), "dragon64");
   CHECK_STR(settings_get("hd0"), "");
   CHECK_STR(settings_get("volume"), "5");
   CHECK(settings_get("x") == NULL);
   CHECK(settings_get("network") == NULL);

   // What doesn't fit is refused, not cut.
   char longer[400];
   memset(longer, 'a', sizeof(longer) - 1);
   longer[sizeof(longer) - 1] = '\0';
   CHECK(settings_set("hd0", longer) == 0);
   CHECK(settings_set(longer, "1") == 0);
   CHECK_STR(settings_get("hd0"), "");
}

static void test_settings_profile(void) {
   static const char main_file[] =
       "# my note\r\nmachine=coco2bus\r\nnetwork=wlan\r\n"
       "hd0=disks/main.vhd\r\nwebui=1\r\nvolume=9";
   fresh_card();
   write_file("/bmcoco.cfg", main_file);
   make_profile("os9", "name=OS-9\n");
   // A shared setting in a profile's file doesn't count.
   write_file("/profiles/os9/bmcoco.cfg", "machine=coco3\nnetwork=off\n");
   write_file("/profiles/active.txt", "profile=os9\n");
   settings_load();
   CHECK_STR(profiles_running()->id, "os9");
   CHECK_STR(settings_get("machine"), "coco3");
   CHECK_STR(settings_get("network"), "wlan");
   CHECK_STR(settings_get("webui"), "1");
   CHECK(settings_get("hd0") == NULL);     // Main's own
   CHECK(settings_get("volume") == NULL);

   // Its own settings: Main's file isn't written.
   CHECK(settings_set("hd0", "disks/os9.vhd") == 1);
   CHECK(settings_save() == 1);
   CHECK_STR(read_file("/bmcoco.cfg"), main_file);
   CHECK_STR(read_file("/profiles/os9/bmcoco.cfg"),
             HEADER "machine=coco3\r\nhd0=disks/os9.vhd\r\n");

   // A shared one goes to Main's file, which keeps the rest and comments.
   CHECK(settings_set("network", "ethernet") == 1);
   CHECK(settings_set("timezone", "-300") == 1);
   CHECK(settings_save() == 1);
   CHECK_STR(read_file("/bmcoco.cfg"),
             "# my note\r\nmachine=coco2bus\r\nhd0=disks/main.vhd\r\n"
             "volume=9\r\nnetwork=ethernet\r\nwebui=1\r\n"
             "timezone=-300\r\n");
   CHECK_STR(read_file("/profiles/os9/bmcoco.cfg"),
             HEADER "machine=coco3\r\nhd0=disks/os9.vhd\r\n");

   // Back in Main: its own settings, with the shared ones as changed.
   CHECK(profiles_switch_to("main") == PROFILES_OK);
   settings_load();
   CHECK_STR(settings_get("machine"), "coco2bus");
   CHECK_STR(settings_get("hd0"), "disks/main.vhd");
   CHECK_STR(settings_get("network"), "ethernet");

   // No /bmcoco.cfg yet: a shared setting makes one.
   CHECK(profiles_switch_to("os9") == PROFILES_OK);
   CHECK(sd_unlink("/bmcoco.cfg") == 0);
   settings_load();
   CHECK(settings_get("network") == NULL);
   CHECK(settings_set("network", "wlan") == 1);
   CHECK(settings_save() == 1);
   CHECK_STR(read_file("/bmcoco.cfg"), HEADER "network=wlan\r\n");
}

static void test_settings_new_profile(void) {
   fresh_card();
   write_file("/bmcoco.cfg", "machine=coco3\nwebui_pin=1234\nrotate=90\n");
   settings_load();
   char id[PROFILES_MAX_ID_LEN + 1];
   CHECK(profiles_create("Game", id, sizeof(id)) == PROFILES_OK);
   CHECK(settings_save_to_profile(id) == 1);
   // Without the shared ones, the PIN among them.
   CHECK_STR(read_file("/profiles/game/bmcoco.cfg"),
             HEADER "machine=coco3\r\nrotate=90\r\n");
   CHECK_STR(read_file("/bmcoco.cfg"),
             "machine=coco3\nwebui_pin=1234\nrotate=90\n");

   // Deleting it takes its bmcoco.cfg along.
   CHECK(profiles_delete(id) == PROFILES_OK);
   CHECK(!exists("/profiles/game"));

   // A folder that isn't there.
   CHECK(settings_save_to_profile("gone") == 0);
}

int main(void) {
   char root[] = "/tmp/bmcoco-profiles-test-XXXXXX";
   if (mkdtemp(root) == NULL) {
      perror("mkdtemp");
      return 1;
   }
   snprintf(card_root, sizeof(card_root), "%s", root);
   setenv("SD_TEST_ROOT", root, 1);

   test_kv_parse();
   test_kv_append();
   test_profile_parse();
   test_profile_format();
   test_active_parse();
   test_ids();
   test_no_profiles();
   test_boot_profile();
   test_switch_to();
   test_paths();
   test_read_value();
   test_list();
   test_create();
   test_rename();
   test_delete();
   test_settings_main();
   test_settings_profile();
   test_settings_new_profile();

   remove_tree(root);

   if (failures) {
      fprintf(stderr, "profiles tests: %d failure(s)\n", failures);
      return 1;
   }
   printf("profiles tests passed\n");
   return 0;
}
