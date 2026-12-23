/*
 * blockdev_files.h - included ahead of XRoar's blockdev.c (the Makefile), so
 * that it reads and writes hard disk images through imgfile.c.
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#ifndef BMCOCO_BLOCKDEV_FILES_H
#define BMCOCO_BLOCKDEV_FILES_H

/* First, so that the names are only changed where blockdev.c uses them. */
#include <stdio.h>
#include "imgfile.h"

#define fopen imgfile_open
#define fseeko imgfile_seek
#define fread imgfile_read
#define fwrite imgfile_write
#define fclose imgfile_close

#endif
