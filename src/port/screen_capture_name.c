/*
 * screen_capture_name.c - labels derived from media filenames.
 * Source: BMA800XL's screen capture filename convention.
 *
 * Modified for BMCoco: BMCoco's names; "coco" when there is no label.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "screen_capture_name.h"

#include <stddef.h>
#include <string.h>
#include <strings.h>

void bmcoco_capture_label(const char *path, char label[BMCOCO_CAPTURE_LABEL_MAX])
{
	const char *base = path;
	const char *end;
	size_t len = 0;
	int separator = 0;

	if (path != NULL) {
		for (end = path; *end != '\0'; ++end)
			if (*end == '/' || *end == '\\' || *end == ':')
				base = end + 1;
		const char *extension = strrchr(base, '.');
		if (extension != NULL)
			end = extension;
		for (; base < end; ++base) {
			unsigned char c = *base;
			if (c >= 'A' && c <= 'Z')
				c += 'a' - 'A';
			if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
				separator = len != 0;
				continue;
			}
			if (len + separator + 1 >= BMCOCO_CAPTURE_LABEL_MAX)
				break;
			if (separator)
				label[len++] = '-';
			label[len++] = c;
			separator = 0;
		}
	}
	if (len == 0)
		strcpy(label, "coco");
	else
		label[len] = '\0';
}

unsigned bmcoco_capture_number(const char *name)
{
	unsigned number = 0;
	int i;
	for (i = 0; i < BMCOCO_CAPTURE_NUMBER_WIDTH; ++i) {
		if (*name < '0' || *name > '9')
			return 0;
		number = number * 10 + (*name++ - '0');
	}
	if (*name != '-')
		return 0;
	++name;
	const char *extension = strrchr(name, '.');
	return extension != NULL && extension != name &&
	       strcasecmp(extension, ".png") == 0 ? number : 0;
}
