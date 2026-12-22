/*
 * profile_summary.c - what a profile sets up, from its bmcoco.cfg.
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
 * Source: BMA800XL's src/port/profile_summary.c.
 *
 * Modified for BMCoco: a CoCo setup.
 */

#include "top-config.h"

#include <stdio.h>
#include <string.h>

#include "cart.h"
#include "machine.h"
#include "slist.h"
#include "xroar.h"

#include "../profiles/profiles.h"
#include "../settings.h"
#include "profile_summary.h"

/* Copies TEXT, cut to fit. */
static void copy(char *out, size_t size, const char *text)
{
	size_t n = strlen(text);
	if (n >= size)
		n = size - 1;
	memcpy(out, text, n);
	out[n] = '\0';
}

static void read_value(const char *id, const char *key, char *out, int size)
{
	profiles_read_value(id, SETTINGS_FILE, key, out, size);
}

/* The file's name, without its folder. */
static void read_file_name(const char *id, const char *key, char *out, size_t size)
{
	char path[256];
	const char *name;
	read_value(id, key, path, sizeof path);
	name = strrchr(path, '/');
	name = name != NULL ? name + 1 : strrchr(path, ':') != NULL ? strrchr(path, ':') + 1 : path;
	copy(out, size, name);
}

/* The built in cartridge called NAME, as XRoar describes it. Not
   cart_config_by_name(), which takes a file name as a new cartridge. */
static const char *cart_text(const char *name)
{
	struct slist *l;
	for (l = cart_config_list(); l != NULL; l = l->next) {
		struct cart_config *cc = l->data;
		if (strcmp(cc->name, name) == 0)
			return cc->description ? cc->description : name;
	}
	return name;
}

void bmcoco_profile_summary(const char *id, ProfileSummary *s)
{
	char machine[64], key[96], value[256];
	struct machine_config *mc;
	int d;

	memset(s, 0, sizeof *s);
	read_value(id, "machine", machine, sizeof machine);
	mc = machine[0] ? machine_config_by_name(machine) : NULL;
	copy(s->machine, sizeof s->machine,
	     mc != NULL && mc->description != NULL ? mc->description
	     : machine[0] ? machine : "Default machine");
	/* With no machine set it is the one the ROMs decide on, which is only
	   known for the profile running. */
	if (machine[0] == '\0' && strcmp(id, profiles_running()->id) == 0
	    && xroar.machine_config != NULL) {
		mc = xroar.machine_config;
		copy(machine, sizeof machine, mc->name);
		if (mc->description != NULL)
			copy(s->machine, sizeof s->machine, mc->description);
	}
	if (machine[0] != '\0') {
		snprintf(key, sizeof key, "ram_%s", machine);
		read_value(id, key, value, sizeof value);
		if (value[0] != '\0')
			snprintf(s->memory, sizeof s->memory, "%.12sK", value);
		snprintf(key, sizeof key, "cart_%s", machine);
		read_value(id, key, value, sizeof value);
		if (value[0] != '\0')
			copy(s->cartridge, sizeof s->cartridge,
			     strcmp(value, "none") == 0 ? "None" : cart_text(value));
	}
	for (d = 0; d < 2; d++) {
		snprintf(key, sizeof key, "hd%d", d);
		read_file_name(id, key, s->hard_disk[d], sizeof s->hard_disk[d]);
	}
	read_value(id, "becker_ip", s->drivewire, sizeof s->drivewire);
	if (s->drivewire[0] == '\0')
		read_file_name(id, "dw0", s->drivewire, sizeof s->drivewire);
	read_value(id, "keyboard", s->keyboard, sizeof s->keyboard);
	read_value(id, "rotate", value, sizeof value);
	if (value[0] != '\0' && strcmp(value, "0") != 0)
		snprintf(s->rotation, sizeof s->rotation, "%.8s degrees", value);
	read_file_name(id, "autostart", s->autostart, sizeof s->autostart);
}
