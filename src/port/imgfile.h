/*
 * imgfile.h - hard disk and DriveWire images, read and written in big
 * pieces (imgfile.c).
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#ifndef BMCOCO_IMGFILE_H
#define BMCOCO_IMGFILE_H

#include <stdio.h>
#include <sys/types.h>

/* As fopen(), fseeko() (from the start only), fread(), fwrite() and
   fclose(). A file opened here may only be used with these. */
FILE *imgfile_open(const char *path, const char *mode);
int imgfile_seek(FILE *fp, off_t offset, int whence);
size_t imgfile_read(void *data, size_t size, size_t count, FILE *fp);
size_t imgfile_write(const void *data, size_t size, size_t count, FILE *fp);
int imgfile_close(FILE *fp);

/* Writes out what is waiting; 0 if that failed. */
int imgfile_flush(void);
/* Often: writes out what has waited long enough. */
void imgfile_tick(void);
/* Once a second: forgets what was read ahead and not used since. */
void imgfile_expire(void);
/* The log's line on how long the CoCo waited, if it used these images. */
void imgfile_report(void);

#endif
