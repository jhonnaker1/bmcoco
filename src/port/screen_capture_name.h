/*
 * screen_capture_name.h - labels derived from media filenames.
 * Source: BMA800XL's screen capture filename convention.
 *
 * Modified for BMCoco: BMCoco's names.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef BMCOCO_SCREEN_CAPTURE_NAME_H
#define BMCOCO_SCREEN_CAPTURE_NAME_H

#define BMCOCO_CAPTURE_LABEL_MAX 64
#define BMCOCO_CAPTURE_NUMBER_WIDTH 6
#define BMCOCO_CAPTURE_NUMBER_MAX 999999U

void bmcoco_capture_label(const char *path, char label[BMCOCO_CAPTURE_LABEL_MAX]);
/* Returns zero for names outside the numbered PNG convention. */
unsigned bmcoco_capture_number(const char *name);

#endif
