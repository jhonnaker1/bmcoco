/*
 * vdisk_fopen.h - included ahead of XRoar's vdisk.c (the Makefile), so that
 * it opens floppy disk images with bmcoco_disk_fopen() (platform.c).
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#ifndef BMCOCO_VDISK_FOPEN_H
#define BMCOCO_VDISK_FOPEN_H

/* First, so that the name is only changed where vdisk.c uses it. */
#include <stdio.h>

FILE *bmcoco_disk_fopen(const char *path, const char *mode);

#define fopen bmcoco_disk_fopen

#endif
