/*
 * becker.c - XRoar's Becker port, for BMCoco.
 *
 * The Becker port connects the CoCo to a DriveWire server, which serves
 * it disk images and more. A cartridge with a Becker port (RS-DOS with
 * Becker port, or the IDE interface) uses it with HDB-DOS or NitrOS-9's
 * DriveWire drivers. This is XRoar's becker.c (the same interface,
 * becker.h), made to suit a bare metal Pi:
 *
 *  - The server is BMCoco's own (src/port/dwserver.c) unless an address
 *    is set for one on another computer (a PC running DriveWire 4, or
 *    pyDriveWire): no address, "builtin", or this Pi's own (127.0.0.1,
 *    localhost: nothing else can listen there) mean the built-in one.
 *  - Nothing ever waits: the connection (host_tcp_*, on the Pi Circle's
 *    own sockets rather than the C library's, see host.h) is read and
 *    written without waiting, so the emulation goes on while the server
 *    is slow, gone, or not there yet.
 *  - It connects once the Pi has a network address, and if the server
 *    can't be reached it tries again 10 seconds later, whenever the CoCo
 *    looks at the port; a server that closes the connection is the same.
 *    What the CoCo wrote before it connected (up to 512 bytes) is sent
 *    then.
 *  - What the CoCo writes is gathered and sent together, once it reads the
 *    port (for the reply), or at the end of the frame: the CoCo writes a
 *    byte at a time, and sent as it came each would be a network packet of
 *    its own, a sector written 263 of them. A FujiNet on Wi-Fi drops some
 *    of a flood of packets that small, and waiting for them to be sent
 *    again broke its commands (CRC errors, hangs).
 *  - Connecting happens in the background (host_run_in_background), as
 *    Circle has no non-blocking connect, and a server that doesn't answer
 *    (no DriveWire server at that address) takes Circle about 3 minutes
 *    to give up on. Until it connects, the port reads as empty, which
 *    NitrOS-9 and HDB-DOS take as no DriveWire server.
 *  - Replies come back within the frame: Circle runs the network only when
 *    the emulator lets it, once a frame, so a request and its reply would
 *    take one or two frames each, slower than a serial cable. While the
 *    CoCo waits for a reply, the port lets the network run every half
 *    millisecond (an idea of a BMCoco tester's), for a quarter of a second
 *    after anything was last sent or came: a reply can come in several
 *    packets.
 *
 * The server is becker_ip and becker_port in cmdline.txt (or the menu's
 * DriveWire page): XRoar's -becker-ip and -becker-port. becker_log=1 logs
 * what goes to and from a server on another computer, with the time in
 * milliseconds: each send (its first 16 bytes), each part of a reply (its
 * first 8) and how long after the last send it came, and a reply not come
 * within half a second; for finding where a server (a FujiNet on Wi-Fi,
 * say) is slow or out of step.
 *
 * This file is part of BMCoco, a bare metal Tandy Color Computer emulator for
 * the Raspberry Pi. See LICENSE for licensing details.
 */

#include "top-config.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "xalloc.h"

#include "becker.h"
#include "logging.h"
#include "xroar.h"

#include "../host.h"
#include "activity.h"
#include "bmcoco.h"
#include "dwserver.h"

#define INPUT_BUFFER_SIZE 262
#define OUTPUT_BUFFER_SIZE 512
/* How long after the last bytes sent or come the port goes on letting the
   network run while the CoCo waits. */
#define AWAIT_SECONDS 0.25
#define RETRY_SECONDS 10.0
/* The least time before a lost packet is sent again (see try_connect()). */
#define BECKER_MIN_RESEND_MS 300
/* How often the network runs while the CoCo waits for a reply. */
#define POLL_SECONDS 0.0005

/* A connection being made in the background. Whichever finishes with it
   last, the background job or the Becker port giving up on it, frees it:
   state goes from CONNECTING to DONE (the job) or ABANDONED (the port)
   just once. */
enum { CONNECTING, DONE, ABANDONED };
struct connection {
	char host[64];
	char port[16];
	int state;
	int fd;          /* when DONE: the connection, or -1 */
	int no_host;     /* when DONE: the name couldn't be found */
};

struct becker {
	int sockfd;
	struct connection *connecting;
	double next_try;
	int failed_logged;
	uint8_t input_buf[INPUT_BUFFER_SIZE];
	int input_buf_ptr;
	int input_buf_length;
	uint8_t output_buf[OUTPUT_BUFFER_SIZE];
	int output_buf_length;
	int builtin;  /* talking to the built-in server */
	double awaiting_until; /* waiting for a reply until then */
	double last_poll;
	int bad_port_logged;
	int log;              /* becker_log=1 */
	double last_send;     /* when something was last sent (becker_log) */
	int late_logged;      /* the wait for a reply has been logged */
};

/* TRUE if the server is the built-in one. Looked at each time, so that
   the menu can change it. */
static int builtin_server(void)
{
	const char *ip = xroar.cfg.becker.ip;
	if (ip == NULL || ip[0] == '\0' || strcasecmp(ip, "builtin") == 0)
		return 1;
#ifndef BMCOCO_HOST_LIBC
	/* On the Pi, nothing else can be here. (On a PC a server can.) */
	if (strcmp(ip, "127.0.0.1") == 0 || strcasecmp(ip, "localhost") == 0)
		return 1;
#endif
	return 0;
}

static void disconnect(struct becker *b);

/* TRUE if B uses the built-in server; starts using it, or stops, if the
   setting changed. */
static int use_builtin(struct becker *b)
{
	int builtin = builtin_server();
	if (builtin != b->builtin) {
		disconnect(b);
		dwserver_reset();
		b->builtin = builtin;
		if (builtin)
			LOG_PRINT("Becker port: the built-in DriveWire server\n");
	}
	return builtin;
}

static void abandon(struct becker *b);

static void disconnect(struct becker *b)
{
	abandon(b);
	if (b->sockfd >= 0)
		host_tcp_close(b->sockfd);
	b->sockfd = -1;
	b->input_buf_ptr = b->input_buf_length = 0;
	b->output_buf_length = 0;
	b->awaiting_until = 0.0;
}

/* The background job: looks up the server and connects to it, which may
   wait for minutes. */
static void connect_job(void *arg)
{
	struct connection *c = arg;
	int fd = host_tcp_connect(c->host, c->port), expected = CONNECTING;

	c->no_host = fd == -2;
	if (fd < 0)
		fd = -1;
	c->fd = fd;
	if (!__atomic_compare_exchange_n(&c->state, &expected, DONE, 0,
	                                 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		/* The Becker port has gone (the cartridge was taken out). */
		if (fd >= 0)
			host_tcp_close(fd);
		free(c);
	}
}

/* Stops waiting for a connection being made. */
static void abandon(struct becker *b)
{
	struct connection *c = b->connecting;
	int expected = CONNECTING;
	if (c == NULL)
		return;
	b->connecting = NULL;
	if (!__atomic_compare_exchange_n(&c->state, &expected, ABANDONED, 0,
	                                 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		/* It had finished. */
		if (c->fd >= 0)
			host_tcp_close(c->fd);
		free(c);
	}
}

/* TRUE if PORT is a port number, 1 to 65535. */
static int valid_port(const char *port)
{
	char *end;
	unsigned long n = strtoul(port, &end, 10);
	return end != port && *end == '\0' && n >= 1 && n <= 65535;
}

/* Connects to the server, if it isn't connected and it's time to try:
   starts connecting in the background, and later takes the connection. */
static void try_connect(struct becker *b)
{
	const char *host = xroar.cfg.becker.ip ? xroar.cfg.becker.ip : BECKER_IP_DEFAULT;
	const char *port = xroar.cfg.becker.port ? xroar.cfg.becker.port : BECKER_PORT_DEFAULT;
	char address[32];
	double now = host_time();
	struct connection *c = b->connecting;

	if (b->sockfd >= 0)
		return;
	if (c != NULL) {
		if (__atomic_load_n(&c->state, __ATOMIC_ACQUIRE) != DONE)
			return;
		b->connecting = NULL;
		b->next_try = now + RETRY_SECONDS;
		if (c->fd >= 0) {
			b->sockfd = c->fd;
			b->failed_logged = 0;
			/* A FujiNet waits at most 500 ms for each byte of a
			   command: a packet lost on Wi-Fi has to be sent again
			   sooner than Circle's 1 s, or the command fails (CRC
			   errors) and the two go out of step (hangs). 300 ms is
			   above the time most peers hold back an ACK (Windows
			   200 ms, an ESP32's lwIP 250 ms). */
			host_tcp_set_min_resend(b->sockfd, BECKER_MIN_RESEND_MS);
			LOG_PRINT("Becker port: connected to DriveWire server %s:%s\n", c->host, c->port);
		} else if (!b->failed_logged) {
			if (c->no_host)
				LOG_WARN("Becker port: can't find DriveWire server %s:%s\n", c->host, c->port);
			else
				LOG_WARN("Becker port: can't connect to DriveWire server %s:%s; "
				         "trying again every %.0f s\n", c->host, c->port, RETRY_SECONDS);
			b->failed_logged = 1;
		}
		free(c);
		return;
	}
	if (now < b->next_try)
		return;
	if (!valid_port(port)) {
		if (!b->bad_port_logged)
			LOG_WARN("Becker port: the DriveWire server's port (%s) must be a "
			         "number from 1 to 65535\n", port);
		b->bad_port_logged = 1;
		b->next_try = now + RETRY_SECONDS;
		return;
	}
	/* No network yet (it starts after the emulator): look again in a
	   second. */
	if (!host_network_address(address, sizeof(address))) {
		b->next_try = now + 1.0;
		return;
	}
	b->next_try = now + RETRY_SECONDS;

	c = xmalloc(sizeof(*c));
	*c = (struct connection){0};
	snprintf(c->host, sizeof(c->host), "%s", host);
	snprintf(c->port, sizeof(c->port), "%s", port);
	c->state = CONNECTING;
	c->fd = -1;
	if (!host_run_in_background(connect_job, c)) {
		free(c);
		return;
	}
	b->connecting = c;
}

static void write_output(struct becker *b);

/* becker_log=1: one line, the time in ms, WHAT and up to MAX of the N
   bytes. */
static void log_bytes(const char *what, const uint8_t *data, int n, int max, const char *extra)
{
	char hex[3 * 16 + 1];
	int i, len = 0;
	for (i = 0; i < n && i < max && i < 16; i++)
		len += snprintf(hex + len, sizeof hex - len, " %02x", data[i]);
	hex[len] = '\0';
	LOG_PRINT("Becker %.1f ms: %s %d%s:%s%s\n", host_time() * 1000.0, what, n,
	          extra, hex, n > max ? " ..." : "");
}

static void fetch_input(struct becker *b)
{
	int got;
	if (b->sockfd < 0 || b->input_buf_ptr < b->input_buf_length)
		return;
	got = host_tcp_recv(b->sockfd, b->input_buf, INPUT_BUFFER_SIZE);
	if (got > 0) {
		if (b->log) {
			char after[40];
			snprintf(after, sizeof after, " (%.1f ms after the send)",
			         (host_time() - b->last_send) * 1000.0);
			log_bytes("got", b->input_buf, got, 8, after);
			b->late_logged = 0;
		}
		b->input_buf_ptr = 0;
		b->input_buf_length = got;
		/* More of the reply may be on its way. */
		b->awaiting_until = host_time() + AWAIT_SECONDS;
	} else if (got < 0) {
		LOG_WARN("Becker port: the DriveWire server closed the connection\n");
		disconnect(b);
	}
}

/* While the CoCo waits for a reply that hasn't come, lets the network run
   now and then, rather than only once a frame. */
static void poll_network(struct becker *b)
{
	double now;
	if (b->sockfd < 0 || b->input_buf_ptr < b->input_buf_length)
		return;
	now = host_time();
	if (now >= b->awaiting_until)
		return;
	if (now - b->last_poll < POLL_SECONDS)
		return;
	b->last_poll = now;
	host_yield();
	fetch_input(b);
}

static void write_output(struct becker *b)
{
	int sent;
	if (b->sockfd < 0 || b->output_buf_length == 0)
		return;
	sent = host_tcp_send(b->sockfd, b->output_buf, (unsigned) b->output_buf_length);
	if (sent > 0) {
		if (b->log) {
			log_bytes("sent", b->output_buf, sent, 16, "");
			b->last_send = host_time();
			b->late_logged = 0;
		}
		memmove(b->output_buf, b->output_buf + sent, (size_t) (b->output_buf_length - sent));
		b->output_buf_length -= sent;
		b->awaiting_until = host_time() + AWAIT_SECONDS;
	} else if (sent < 0) {
		LOG_WARN("Becker port: can't send to the DriveWire server\n");
		disconnect(b);
	}
}

/* The Becker port in use, if any: what it has gathered is sent at the end
   of each frame. */
static struct becker *current;

struct becker *becker_open(void)
{
	struct becker *b = xmalloc(sizeof(*b));
	*b = (struct becker){0};
	b->sockfd = -1;
	b->builtin = -1;
	b->log = host_option_int("becker_log", 0) != 0;
	if (!use_builtin(b))
		try_connect(b);
	current = b;
	return b;
}

void becker_close(struct becker *b)
{
	if (b == NULL)
		return;
	if (current == b)
		current = NULL;
	disconnect(b);
	/* The cartridge is gone (another machine, or taken out): NitrOS-9's
	   channels on the built-in server go with it, even if the next
	   machine has no Becker port to reset them. */
	if (b->builtin == 1)
		dwserver_reset();
	free(b);
}

void becker_reset(struct becker *b)
{
	if (b->builtin == 1)
		dwserver_reset();
	activity_dw_reset();
}

uint8_t becker_read_status(struct becker *b)
{
	if (use_builtin(b))
		return dwserver_ready() ? 0x02 : 0x00;
	try_connect(b);
	write_output(b);   /* anything written before it connected */
	fetch_input(b);
	poll_network(b);
	if (b->log && !b->late_logged && b->sockfd >= 0 && b->last_send > 0.0
	    && b->input_buf_ptr >= b->input_buf_length && host_time() - b->last_send > 0.5) {
		/* The CoCo is looking for a reply that hasn't come. */
		LOG_PRINT("Becker %.1f ms: no reply 0.5 s after the last send\n", host_time() * 1000.0);
		b->late_logged = 1;
	}
	return b->input_buf_ptr < b->input_buf_length ? 0x02 : 0x00;
}

uint8_t becker_read_data(struct becker *b)
{
	uint8_t r;
	if (use_builtin(b)) {
		if (!dwserver_ready())
			return 0x00;
		r = dwserver_read();
		activity_dw_read(r);
		return r;
	}
	write_output(b);
	fetch_input(b);
	if (b->input_buf_ptr >= b->input_buf_length)
		return 0x00;
	r = b->input_buf[b->input_buf_ptr++];
	if (b->input_buf_ptr == b->input_buf_length)
		b->input_buf_ptr = b->input_buf_length = 0;
	activity_dw_read(r);
	return r;
}

void becker_write_data(struct becker *b, uint8_t D)
{
	activity_dw_write(D);
	if (use_builtin(b)) {
		dwserver_write(D);
		return;
	}
	try_connect(b);
	if (b->output_buf_length == OUTPUT_BUFFER_SIZE)
		write_output(b);
	if (b->output_buf_length < OUTPUT_BUFFER_SIZE)
		b->output_buf[b->output_buf_length++] = D;
}

void bmcoco_becker_frame(void)
{
	if (current != NULL && current->builtin == 0)
		write_output(current);
}
