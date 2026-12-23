/*
 * imgfile_test.c - tests src/port/imgfile.c: reads and writes as the CoCo's
 * hard disk interfaces and DriveWire make them, on two images at once, each
 * read and the images at the end compared with copies in memory; how many
 * reads and writes of the files that took; and a write that fails.
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#include <stdlib.h>
#include <unistd.h>

/* Writes of the files fail while this is set. */
static int fail_writes;
static ssize_t test_write(int fd, const void *data, size_t size)
{
	return fail_writes ? -1 : write(fd, data, size);
}
#define write(fd, data, size) test_write(fd, data, size)
#include "../../src/port/imgfile.c"
#undef write

static double now;
double host_time(void) { return now; }

static int failures;
static void check(int ok, const char *what)
{
	printf("%s  imgfile: %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok)
		failures++;
}

#define SIZE (2 * 1024 * 1024 + 77)
#define GROWN (SIZE + 64 * 1024)
static uint8_t copy[2][GROWN], buffer[GROWN];
static off_t length[2] = { SIZE, SIZE };
static const char *const names[2] = { "image0.tmp", "image1.tmp" };

static int file_is_copy(int i)
{
	FILE *f = fopen(names[i], "rb");
	size_t n = f ? fread(buffer, 1, sizeof buffer, f) : 0;
	if (f)
		fclose(f);
	return n == (size_t) length[i] && memcmp(buffer, copy[i], n) == 0;
}

int main(void)
{
	FILE *fp[2], *extra[FILES];
	uint8_t sector[512];
	int i, k, ok;
	unsigned step;
	srand(1);
	for (i = 0; i < 2; i++) {
		FILE *f = fopen(names[i], "wb");
		for (k = 0; k < SIZE; k++)
			copy[i][k] = (uint8_t) rand();
		if (f == NULL || fwrite(copy[i], 1, SIZE, f) != SIZE || fclose(f) != 0)
			return 1;
		fp[i] = imgfile_open(names[i], "r+b");
		if (fp[i] == NULL)
			return 1;
	}

	/* One after another: few reads and writes of the file. */
	memset(times, 0, sizeof times);
	for (ok = 1, k = 0; k < 512; k++) {
		ok &= imgfile_seek(fp[0], k * 256, SEEK_SET) == 0
		      && imgfile_read(sector, 1, 256, fp[0]) == 256
		      && memcmp(sector, copy[0] + k * 256, 256) == 0;
	}
	check(ok && times[0].pieces <= 8, "512 sectors read in order in 8 pieces or fewer");
	for (ok = 1, k = 0; k < 512; k++) {
		memset(copy[0] + k * 256, k, 256);
		ok &= imgfile_seek(fp[0], k * 256, SEEK_SET) == 0
		      && imgfile_write(copy[0] + k * 256, 256, 1, fp[0]) == 1;
	}
	check(ok && times[1].pieces == 4, "512 sectors written in order in 4 pieces");

	/* Gathered writes don't wait longer than WRITE_DELAY. */
	memset(copy[0] + 5000 * 256, 9, 256);
	imgfile_seek(fp[0], 5000 * 256, SEEK_SET);
	imgfile_write(copy[0] + 5000 * 256, 256, 1, fp[0]);
	imgfile_tick();
	ok = !file_is_copy(0);
	now += WRITE_DELAY;
	imgfile_tick();
	check(ok && file_is_copy(0), "a write reaches the file a tenth of a second later");

	/* Anything, anywhere: runs of sectors, past the end now and then. */
	for (ok = 1, step = 0; step < 200000 && ok; step++) {
		static off_t at[2];
		size_t size = rand() % 2 ? 256 : 512;
		i = rand() % 2;
		if (rand() % 8 == 0)
			at[i] = (off_t) (rand() % (SIZE / 256)) * 256 + (i ? 77 : 0);
		if (rand() % 4000 == 0 && length[i] + 512 <= GROWN)
			at[i] = length[i];
		imgfile_seek(fp[i], at[i], SEEK_SET);
		if (rand() % 3 == 0 && at[i] + (off_t) size <= GROWN) {
			memset(sector, rand(), size);
			memcpy(copy[i] + at[i], sector, size);
			ok = imgfile_write(sector, size, 1, fp[i]) == 1;
			if (at[i] + (off_t) size > length[i])
				length[i] = at[i] + (off_t) size;
		} else {
			size_t want = at[i] >= length[i] ? 0 :
			              at[i] + (off_t) size > length[i] ? (size_t) (length[i] - at[i]) : size;
			ok = imgfile_read(sector, 1, size, fp[i]) == want
			     && memcmp(sector, copy[i] + at[i], want) == 0;
		}
		at[i] += (off_t) size;
		if (at[i] > length[i])
			at[i] = 0;
		now += 0.004;
		imgfile_tick();
		if (step % 250 == 0)
			imgfile_expire();
	}
	check(ok, "200000 reads and writes on two images, each read right");
	check(length[0] > SIZE && length[1] > SIZE, "both images grew");

	/* The card fails: the next write is told, and the one after works. */
	imgfile_flush();
	imgfile_seek(fp[0], 0, SEEK_SET);
	imgfile_read(sector, 1, 256, fp[0]);
	memset(sector, 0xee, 256);
	imgfile_seek(fp[0], 0, SEEK_SET);
	ok = imgfile_write(sector, 256, 1, fp[0]) == 1;
	fail_writes = 1;
	now += 1.0;
	imgfile_tick();
	fail_writes = 0;
	imgfile_seek(fp[0], 0, SEEK_SET);
	ok &= imgfile_read(buffer, 1, 256, fp[0]) == 256 && memcmp(buffer, copy[0], 256) == 0;
	imgfile_seek(fp[1], 0, SEEK_SET);
	ok &= imgfile_write(copy[1], 256, 1, fp[1]) == 1;
	imgfile_seek(fp[0], 0, SEEK_SET);
	ok &= imgfile_write(copy[0], 256, 1, fp[0]) == 0;
	imgfile_seek(fp[0], 0, SEEK_SET);
	ok &= imgfile_write(copy[0], 256, 1, fp[0]) == 1;
	check(ok, "a failed write is told to that image's next write only");

	for (k = 0; k < FILES - 2; k++)
		extra[k] = imgfile_open(names[0], "rb");
	ok = extra[FILES - 3] != NULL && imgfile_open(names[0], "rb") == NULL;
	for (k = 0; k < FILES - 2; k++)
		ok &= imgfile_close(extra[k]) == 0;
	check(ok, "one image too many is refused");

	ok = imgfile_close(fp[0]) == 0 && imgfile_close(fp[1]) == 0;
	check(ok && file_is_copy(0) && file_is_copy(1), "the images at the end are right");
	remove(names[0]);
	remove(names[1]);
	return failures != 0;
}
