//
// webui.cpp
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
// Modified for BMA800XL from BMC64's src/webui/webui.cpp: always built,
// with the BMA800XL host name, version and power and reset requests;
// BMC64's profiles are removed. Connections are kept open until a request
// arrives on one, so a browser's spare connections neither hold up nor
// lose requests.
//
// Modified for BMCoco: the CoCo machine, files and colours; the screen
// capture and media endpoints, from BMA800XL, for the CoCo's drives,
// cassette, cartridge and hard disks.
//
// Minimal HTTP/1.1 server for the LAN web UI, from BMC64. Runs as two
// Circle scheduler tasks: one accepts connections, the other answers the
// requests on them, one at a time, in the order they arrive. Scheduler
// tasks run when the emulator core yields (once a frame, and while it
// waits), so long I/O loops yield to keep the network stack and the
// emulation going.
//
// Endpoints: GET static assets, GET /api/status, POST /api/reboot,
// POST /api/shutdown, POST /api/reset, GET /api/volumes, GET /api/fs/list, GET /api/fs/download,
// POST /api/fs/upload, POST /api/fs/save, POST /api/fs/delete,
// POST /api/fs/mkdir, POST /api/fs/rename, POST /api/fs/autostart,
// POST /api/screen-capture, POST /api/drive/attach, POST /api/drive/detach,
// POST /api/cart/detach, POST /api/tape/attach, POST /api/tape/detach,
// POST /api/hard-disk/attach, POST /api/hard-disk/detach (in
// webui_media.cpp), GET /api/profiles, POST /api/profiles/switch, POST
// /api/profiles/rename, POST /api/profiles/delete (in webui_profiles.cpp),
// POST /api/webui/disable.
//
// When a PIN is configured, every request must carry HTTP Basic Auth
// (Authorization: Basic base64(<user>:<pin>)); the username is ignored.
//

#include "webui.h"

#if BMC64_WEBUI

#include "webui_assets.h"
#include "webui_fs.h"
#include "webui_http.h"
#include "webui_machine.h"
#include "webui_media.h"
#include "webui_profiles.h"
#include "../port/web_requests.h"

#include <circle/bcmpropertytags.h>
#include <circle/logger.h>
#include <circle/machineinfo.h>
#include <circle/net/in.h>
#include <circle/net/ipaddress.h>
#include <circle/net/netsubsystem.h>
#include <circle/net/socket.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/string.h>
#include <circle/timer.h>
#include <circle/types.h>

#include <stdio.h>
#include <string.h>

// circle_get_network_status() / circle_get_network_ip_address() are the
// C bridge already implemented in src/vice_network.cpp.
extern "C" int circle_get_network_status(void);
extern "C" int circle_get_network_ip_address(char *address,
                                             unsigned int address_size);
// Requests for the emulator's main loop (src/port/platform.c), which acts
// on them between frames: a reboot or power off (after closing the disk
// images so their last writes reach the card), and a cold start.
extern "C" void bmcoco_request_power(int power_off);
extern "C" void bmcoco_request_coldstart(void);

#define WEBUI_LOG              "webui"
#define WEBUI_PORT             80
#define WEBUI_ALT_PORT         8080
#define WEBUI_TASK_STACK       0x10000
#define WEBUI_REQUEST_MAX      4096
#define WEBUI_SLOW_HEADER_MS   1000
// Browsers open spare connections that send nothing until needed. Up to
// this many are kept open, each until it sends a request, is closed by the
// browser, or has been idle this long; with all in use, the one idle the
// longest makes way for a new one.
#define WEBUI_MAX_CONNECTIONS  8
#define WEBUI_IDLE_MS          30000
#define WEBUI_POLL_MS          5
#define WEBUI_LISTEN_BACKLOG   8
#define WEBUI_PIN_MAX          16
#define WEBUI_AUTH_FAIL_MS     500  // slow brute-forcing a wrong PIN

// CNetSubSystem is created with this name in src/kernel.cpp.
#define WEBUI_HOSTNAME         "bmcoco"

namespace {

// Keep in sync with the CIRCLE_NETWORK_* enum in third_party/common/circle.h.
const char *NetStatusText(int status) {
  switch (status) {
  case 0:  return "disabled";
  case 1:  return "Ethernet initializing";
  case 2:  return "waiting for DHCP";
  case 3:  return "connected (Ethernet)";
  case 4:  return "Ethernet unavailable";
  case 5:  return "Ethernet init failed";
  case 6:  return "Wi-Fi config missing";
  case 7:  return "Wi-Fi device initializing";
  case 8:  return "Wi-Fi device init failed";
  case 9:  return "Wi-Fi network init failed";
  case 10: return "Wi-Fi WPA initializing";
  case 11: return "Wi-Fi WPA init failed";
  case 12: return "Wi-Fi connecting";
  case 13: return "connected (Wi-Fi)";
  case 14: return "Wi-Fi connection timeout";
  case 15: return "Wi-Fi unavailable";
  case 16: return "Wi-Fi device not initialized";
  case 17: return "Wi-Fi unsupported";
  case 18: return "Wi-Fi firmware missing";
  default: return "unknown";
  }
}

using webhttp::SendResponse;
using webhttp::SendText;

// Case-insensitive test whether s begins with the (already lowercase) prefix.
boolean CiPrefix(const char *s, const char *lower_prefix) {
  for (; *lower_prefix != '\0'; s++, lower_prefix++) {
    char c = *s;
    if (c >= 'A' && c <= 'Z') {
      c = (char) (c + 32);
    }
    if (c != *lower_prefix) {
      return FALSE;
    }
  }
  return TRUE;
}

// Value of the Content-Length header in a raw request, or -1 if absent.
long ParseContentLength(const char *request) {
  const char *p = request;
  while (*p != '\0') {
    if (CiPrefix(p, "content-length:")) {
      p += 15;
      while (*p == ' ' || *p == '\t') {
        p++;
      }
      long value = 0;
      boolean any = FALSE;
      while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        p++;
        any = TRUE;
      }
      return any ? value : -1;
    }
    const char *nl = strstr(p, "\r\n");
    if (nl == 0) {
      break;
    }
    p = nl + 2;
  }
  return -1;
}

// TRUE if the raw request has a header whose name-and-colon matches
// name_colon (lower case, e.g. "x-bmcoco-web:"). Stops at the blank line so
// body text can't pose as a header.
boolean HasHeader(const char *request, const char *name_colon) {
  const char *p = request;
  while (*p != '\0' && !(p[0] == '\r' && p[1] == '\n')) {
    if (CiPrefix(p, name_colon)) {
      return TRUE;
    }
    const char *nl = strstr(p, "\r\n");
    if (nl == 0) {
      break;
    }
    p = nl + 2;
  }
  return FALSE;
}

const struct webui_asset *FindAsset(const char *path) {
  for (unsigned i = 0; i < g_webui_asset_count; i++) {
    if (strcmp(g_webui_assets[i].path, path) == 0) {
      return &g_webui_assets[i];
    }
  }
  return 0;
}

// SoC temperature as a JSON number ("47.2") into out, or "null" if the
// VideoCore mailbox query fails (e.g. QEMU).
void SocTempField(char *out, unsigned out_size) {
  CBcmPropertyTags tags;
  TPropertyTagTemperature tag;
  tag.nTemperatureId = TEMPERATURE_ID;
  if (tags.GetTag(PROPTAG_GET_TEMPERATURE, &tag, sizeof(tag), sizeof(u32)) &&
      tag.nValue > 0) {
    snprintf(out, out_size, "%u.%01u", tag.nValue / 1000,
             (tag.nValue % 1000) / 100);
  } else {
    strncpy(out, "null", out_size);
    out[out_size - 1] = '\0';
  }
}

// Raspberry Pi firmware "get_throttled" bitmask, forwarded raw and
// decoded client side. These are independent conditions: bit 0/16
// under-voltage (a 5V supply problem), bit 2/18 the ARM clock actually
// being throttled (from under-voltage or the 85C hard thermal limit),
// bit 1/17 the turbo frequency being capped, bit 3/19 the Pi 3B+
// "soft" temp limit (config.txt temp_soft_limit, default 60C): a
// partial throttle easing the ARM clock from 1.4GHz to 1.2GHz. Low
// bits are "now", bits 16-19 "since boot".
// "null" if the mailbox query is unavailable (e.g. QEMU).
void ThrottledField(char *out, unsigned out_size) {
  CBcmPropertyTags tags;
  TPropertyTagSimple tag;
  if (tags.GetTag(PROPTAG_GET_THROTTLED, &tag, sizeof(tag))) {
    snprintf(out, out_size, "%lu", (unsigned long) tag.nValue);
  } else {
    strncpy(out, "null", out_size);
    out[out_size - 1] = '\0';
  }
}

// Copies s into out as the inside of a JSON string (the machine's name,
// which can come from a settings file); characters other than plain text
// are replaced.
void JsonText(const char *s, char *out, unsigned out_size) {
  unsigned n = 0;
  for (; *s != '\0' && n + 2 < out_size; s++) {
    unsigned char c = (unsigned char) *s;
    if (c == '"' || c == '\\') {
      out[n++] = '\\';
      out[n++] = (char) c;
    } else {
      out[n++] = (c < 0x20 || c >= 0x80) ? '?' : (char) c;
    }
  }
  out[n] = '\0';
}

// What is in the machine (webui_media.cpp), and the whole status reply. Each
// path can be up to FILENAME_MAX; kept off the task's stack.
char s_media_json[20 * 1024];
char s_status[21 * 1024];

void HandleStatus(CSocket *socket) {
  char ip[32];
  boolean have_ip = circle_get_network_ip_address(ip, sizeof(ip)) != 0;
  int net_status = circle_get_network_status();
  unsigned uptime = CTimer::Get()->GetUptime();
  const char *model = CMachineInfo::Get()->GetMachineName();

  char soc_temp[16];
  char throttled[16];
  SocTempField(soc_temp, sizeof(soc_temp));
  ThrottledField(throttled, sizeof(throttled));

  // What this machine's web UI can do (webui_machine.h).
  char caps[256];
  if (WebUiMachineCapsJson(caps, sizeof(caps)) < 0) {
    SendText(socket, 500, "Internal Server Error", "status encode error\n");
    return;
  }

  char machine[128];
  JsonText(WebUiMachineName(), machine, sizeof(machine));

  if (WebUiMediaJson(s_media_json, sizeof(s_media_json)) < 0) {
    SendText(socket, 500, "Internal Server Error", "status encode error\n");
    return;
  }

  char *body = s_status;
  int length = snprintf(
      body, sizeof(s_status),
      "{\"hostname\":\"%s\",\"version\":\"%s\",\"git\":\"%s\",\"machine\":\"%s\","
      "\"model\":\"%s\",\"ip\":\"%s\",\"net_status\":%d,\"net_text\":\"%s\","
      "\"uptime_secs\":%u,\"soc_temp_c\":%s,\"throttled\":%s,"
      "\"caps\":%s,%s}",
      WEBUI_HOSTNAME, BMCOCO_VERSION, BMCOCO_GIT, machine,
      model != 0 ? model : "",
      have_ip ? ip : "", net_status, NetStatusText(net_status), uptime,
      soc_temp, throttled, caps, s_media_json);
  if (length < 0 || (unsigned) length >= sizeof(s_status)) {
    SendText(socket, 500, "Internal Server Error", "status encode error\n");
    return;
  }
  SendResponse(socket, 200, "OK", "application/json", body, (unsigned) length);
}

// Server lifecycle flags. s_started guards against a second task;
// g_webui_stop is set by POST /api/webui/disable to end both tasks.
boolean s_started = FALSE;
boolean g_webui_stop = FALSE;

// The open connections no request has arrived on yet. Both tasks run on
// core 0's scheduler, which switches only when a task yields, so they share
// this without a lock.
struct TConnection {
  CSocket *socket;
  CIPAddress ip;
  u16 port;
  u64 since;  // clock ticks
};
TConnection s_connections[WEBUI_MAX_CONNECTIONS];
unsigned s_connection_count = 0;

// The first part of a request, read while looking for one.
char s_first[WEBUI_REQUEST_MAX];

void RemoveConnection(unsigned i) {
  s_connection_count--;
  if (i != s_connection_count) {
    TConnection &last = s_connections[s_connection_count];
    s_connections[i].socket = last.socket;
    s_connections[i].ip.Set(last.ip);
    s_connections[i].port = last.port;
    s_connections[i].since = last.since;
  }
}

void AddConnection(CSocket *socket, const CIPAddress &ip, u16 port) {
  if (s_connection_count == WEBUI_MAX_CONNECTIONS) {
    unsigned oldest = 0;
    for (unsigned i = 1; i < s_connection_count; i++) {
      if (s_connections[i].since < s_connections[oldest].since) {
        oldest = i;
      }
    }
    delete s_connections[oldest].socket;
    RemoveConnection(oldest);
  }
  TConnection &c = s_connections[s_connection_count++];
  c.socket = socket;
  c.ip.Set(ip);
  c.port = port;
  c.since = CTimer::GetClockTicks64();
}

// HTTP Basic Auth PIN; empty means the server is open.
char s_pin[WEBUI_PIN_MAX] = {0};

int Base64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

// Decode base64 src into dst (NUL-terminated). Returns length, or -1 on
// invalid input or overflow.
int Base64Decode(const char *src, char *dst, unsigned dst_size) {
  unsigned out = 0;
  int quad[4];
  int have = 0;
  for (const char *p = src; *p != '\0'; p++) {
    if (*p == '=' || *p == ' ' || *p == '\r' || *p == '\n' || *p == '\t') {
      break;
    }
    int v = Base64Value(*p);
    if (v < 0) return -1;
    quad[have++] = v;
    if (have == 4) {
      if (out + 3 >= dst_size) return -1;
      dst[out++] = (char) ((quad[0] << 2) | (quad[1] >> 4));
      dst[out++] = (char) ((quad[1] << 4) | (quad[2] >> 2));
      dst[out++] = (char) ((quad[2] << 6) | quad[3]);
      have = 0;
    }
  }
  if (have == 2) {
    if (out + 1 >= dst_size) return -1;
    dst[out++] = (char) ((quad[0] << 2) | (quad[1] >> 4));
  } else if (have == 3) {
    if (out + 2 >= dst_size) return -1;
    dst[out++] = (char) ((quad[0] << 2) | (quad[1] >> 4));
    dst[out++] = (char) ((quad[1] << 4) | (quad[2] >> 2));
  } else if (have != 0) {
    return -1;
  }
  dst[out] = '\0';
  return (int) out;
}

enum { AUTH_OK, AUTH_MISSING, AUTH_BAD };

// Check HTTP Basic Auth against s_pin. Returns AUTH_OK when no PIN is
// set, or when the request's Authorization password matches.
int CheckAuth(const char *request) {
  if (s_pin[0] == '\0') {
    return AUTH_OK;
  }

  const char *p = request;
  const char *value = 0;
  while (*p != '\0') {
    if (CiPrefix(p, "authorization:")) {
      value = p + 14;
      break;
    }
    const char *nl = strstr(p, "\r\n");
    if (nl == 0) break;
    p = nl + 2;
  }
  if (value == 0) {
    return AUTH_MISSING;
  }

  while (*value == ' ' || *value == '\t') value++;
  if (!CiPrefix(value, "basic ")) {
    return AUTH_BAD;
  }
  value += 6;
  while (*value == ' ') value++;

  char decoded[128];
  if (Base64Decode(value, decoded, sizeof(decoded)) < 0) {
    return AUTH_BAD;
  }
  const char *colon = strchr(decoded, ':');
  const char *pass = colon != 0 ? colon + 1 : decoded;

  if (strlen(pass) != strlen(s_pin)) {
    return AUTH_BAD;
  }
  unsigned diff = 0;
  for (unsigned i = 0; s_pin[i] != '\0'; i++) {
    diff |= (unsigned char) (pass[i] ^ s_pin[i]);
  }
  return diff == 0 ? AUTH_OK : AUTH_BAD;
}

void Send401(CSocket *socket) {
  const char *body = "authentication required\n";
  char header[256];
  int n = snprintf(
      header, sizeof(header),
      "HTTP/1.1 401 Unauthorized\r\n"
      "WWW-Authenticate: Basic realm=\"BMCoco Web UI - any username, PIN as "
      "password\", charset=\"UTF-8\"\r\n"
      "Content-Type: text/plain; charset=utf-8\r\n"
      "Content-Length: %u\r\n"
      "Connection: close\r\n"
      "Cache-Control: no-store\r\n"
      "\r\n",
      (unsigned) strlen(body));
  if (n > 0 && (unsigned) n < sizeof(header) &&
      webhttp::SendAll(socket, header, (unsigned) n)) {
    webhttp::SendAll(socket, body, (unsigned) strlen(body));
  }
}

// Answers the request that starts with the FIRST_LENGTH bytes in FIRST.
boolean HandleConnection(CSocket *socket, const CIPAddress &client_ip,
                         u16 client_port, const char *first,
                         unsigned first_length) {
  char request[WEBUI_REQUEST_MAX];
  unsigned length = first_length;
  memcpy(request, first, length);
  u64 header_start = CTimer::GetClockTicks64();
  for (;;) {
    request[length] = '\0';
    if (strstr(request, "\r\n\r\n") != 0) {
      break;
    }
    if (length >= sizeof(request) - 1) {
      SendText(socket, 431, "Request Header Fields Too Large",
               "request too large\n");
      return FALSE;
    }
    int n = webhttp::Receive(socket, request + length,
                             sizeof(request) - 1 - length);
    if (n <= 0) {
      // Client closed, timed out, or error part way through a request:
      // logged, with the client it came from.
      CString client;
      client_ip.Format(&client);
      CLogger::Get()->Write(WEBUI_LOG, LogNotice,
                            "Dropped a connection after %lu ms: Receive "
                            "returned %d with %u bytes of request, from %s:%u",
                            (unsigned long) ((CTimer::GetClockTicks64() -
                                              header_start) / (CLOCKHZ / 1000)),
                            n, length, (const char *) client,
                            (unsigned) client_port);
      return FALSE;
    }
    length += (unsigned) n;
  }

  // Headers normally arrive in a millisecond or two; a slow start to a
  // request (a lost packet being resent) shows up here, not in the
  // upload's own timing.
  unsigned long header_ms = (unsigned long)
      ((CTimer::GetClockTicks64() - header_start) / (CLOCKHZ / 1000));
  if (header_ms >= WEBUI_SLOW_HEADER_MS) {
    CString client;
    client_ip.Format(&client);
    CLogger::Get()->Write(WEBUI_LOG, LogNotice,
                          "Request headers took %lu ms (%u bytes), from %s:%u",
                          header_ms, length, (const char *) client,
                          (unsigned) client_port);
  }

  // Body bytes that arrived in the same read(s) as the headers, plus the
  // declared body length (for streamed uploads).
  const unsigned char *body =
      (const unsigned char *) (strstr(request, "\r\n\r\n") + 4);
  unsigned body_prefetched = (unsigned) ((const unsigned char *) (request + length) - body);
  long content_length = ParseContentLength(request);

  char method[8];
  char target[WEBUI_REQUEST_MAX];
  if (sscanf(request, "%7s %4095s", method, target) != 2) {
    SendText(socket, 400, "Bad Request", "bad request line\n");
    return FALSE;
  }

  const char *query = "";
  char *question = strchr(target, '?');
  if (question != 0) {
    *question = '\0';
    query = question + 1;
  }

  boolean is_get = strcmp(method, "GET") == 0;
  boolean is_post = strcmp(method, "POST") == 0;

  int auth = CheckAuth(request);
  if (auth != AUTH_OK) {
    if (auth == AUTH_BAD) {
      CScheduler::Get()->MsSleep(WEBUI_AUTH_FAIL_MS);
    }
    Send401(socket);
    return FALSE;
  }

  if (is_get && strcmp(target, "/api/status") == 0) {
    HandleStatus(socket);
    return FALSE;
  }

  if (is_get && strcmp(target, "/api/volumes") == 0) {
    WebUiFsVolumes(socket);
    return FALSE;
  }

  if (is_get && strcmp(target, "/api/fs/list") == 0) {
    WebUiFsList(socket, query);
    return FALSE;
  }

  if (is_get && strcmp(target, "/api/fs/download") == 0) {
    WebUiFsDownload(socket, query);
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/fs/upload") == 0) {
    WebUiFsUpload(socket, query, body, body_prefetched, content_length);
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/fs/save") == 0) {
    // Rewrites boot/config files, so demand a header that a cross-site form
    // or no-cors fetch cannot send (it would need a CORS preflight, which
    // this server never grants). Stops another site's page from using the
    // browser's cached PIN to change them.
    if (!HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    WebUiFsSave(socket, query, body, body_prefetched, content_length);
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/fs/delete") == 0) {
    // Deleting a whole folder is far more destructive than one file, so it
    // gets the same cross-site protection as /api/fs/save above.
    char recursive[4];
    if (webhttp::QueryParam(query, "recursive", recursive, sizeof(recursive)) &&
        !HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    WebUiFsDelete(socket, query);
    return FALSE;
  }

  if (is_post && (strcmp(target, "/api/fs/mkdir") == 0 ||
                  strcmp(target, "/api/fs/rename") == 0)) {
    // Same cross-site protection as /api/fs/save above.
    if (!HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    if (strcmp(target, "/api/fs/mkdir") == 0) {
      WebUiFsMkdir(socket, query);
    } else {
      WebUiFsRename(socket, query);
    }
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/fs/autostart") == 0) {
    WebUiFsAutostart(socket, query);
    return FALSE;
  }

  if (is_post && (strcmp(target, "/api/drive/attach") == 0 ||
                  strcmp(target, "/api/drive/detach") == 0 ||
                  strcmp(target, "/api/cart/detach") == 0 ||
                  strcmp(target, "/api/tape/attach") == 0 ||
                  strcmp(target, "/api/tape/detach") == 0 ||
                  strcmp(target, "/api/hard-disk/attach") == 0 ||
                  strcmp(target, "/api/hard-disk/detach") == 0)) {
    // Same cross-site protection as /api/fs/save above.
    if (!HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    if (strcmp(target, "/api/drive/attach") == 0) {
      WebUiMediaDriveAttach(socket, query);
    } else if (strcmp(target, "/api/drive/detach") == 0) {
      WebUiMediaDriveDetach(socket, query);
    } else if (strcmp(target, "/api/cart/detach") == 0) {
      WebUiMediaCartDetach(socket);
    } else if (strcmp(target, "/api/tape/attach") == 0) {
      WebUiMediaTapeAttach(socket, query);
    } else if (strcmp(target, "/api/tape/detach") == 0) {
      WebUiMediaTapeDetach(socket);
    } else if (strcmp(target, "/api/hard-disk/attach") == 0) {
      WebUiMediaHardDiskAttach(socket, query);
    } else {
      WebUiMediaHardDiskDetach(socket, query);
    }
    return FALSE;
  }

  if (is_get && strcmp(target, "/api/profiles") == 0) {
    WebUiProfiles(socket);
    return FALSE;
  }

  if (is_post && (strcmp(target, "/api/profiles/switch") == 0 ||
                  strcmp(target, "/api/profiles/rename") == 0 ||
                  strcmp(target, "/api/profiles/delete") == 0)) {
    // Same cross-site protection as /api/fs/save above.
    if (!HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    if (strcmp(target, "/api/profiles/switch") == 0) {
      WebUiProfileSwitch(socket, query);
    } else if (strcmp(target, "/api/profiles/rename") == 0) {
      WebUiProfileRename(socket, query);
    } else {
      WebUiProfileDelete(socket, query);
    }
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/webui/disable") == 0) {
    const char *ok = "{\"ok\":true}";
    SendResponse(socket, 200, "OK", "application/json", ok,
                 (unsigned) strlen(ok));
    CLogger::Get()->Write(WEBUI_LOG, LogNotice,
                          "Web UI stop requested via web UI");
    g_webui_stop = TRUE;
    return FALSE;
  }

  if (is_post && (strcmp(target, "/api/reboot") == 0 ||
                  strcmp(target, "/api/shutdown") == 0)) {
    // Same cross-site protection as /api/fs/save: another site must not be
    // able to restart or power off the machine.
    if (!HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    int power_off = strcmp(target, "/api/shutdown") == 0;
    const char *ok = "{\"ok\":true}";
    SendResponse(socket, 202, "Accepted", "application/json", ok,
                 (unsigned) strlen(ok));
    CLogger::Get()->Write(WEBUI_LOG, LogNotice, "%s requested via web UI",
                          power_off ? "Power off" : "Reboot");
    CScheduler::Get()->MsSleep(250);  // give the socket time to flush
    // Queued for the emulator main loop, which writes out the disk images
    // and then restarts or halts.
    bmcoco_request_power(power_off);
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/reset") == 0) {
    // Queued for the emulator main loop; BMC64 itself keeps running.
    bmcoco_request_coldstart();
    const char *ok = "{\"ok\":true}";
    SendResponse(socket, 202, "Accepted", "application/json", ok,
                 (unsigned) strlen(ok));
    CLogger::Get()->Write(WEBUI_LOG, LogNotice,
                          "Hard reset requested via web UI");
    return FALSE;
  }

  if (is_post && strcmp(target, "/api/screen-capture") == 0) {
    if (!HasHeader(request, "x-bmcoco-web:")) {
      SendText(socket, 403, "Forbidden", "missing X-BMCoco-Web header\n");
      return FALSE;
    }
    if (!bmcoco_request_screen_capture()) {
      SendText(socket, 409, "Conflict", "a screen capture is already in progress\n");
      return FALSE;
    }
    char name[BMCOCO_CAPTURE_FILENAME_MAX];
    const u64 start = CTimer::GetClockTicks64();
    bmcoco_capture_result result;
    do {
      bool timeout = CTimer::GetClockTicks64() - start >= 5 * CLOCKHZ;
      result = bmcoco_screen_capture_result(name, timeout);
      if (result == BMCOCO_CAPTURE_PENDING)
        CScheduler::Get()->MsSleep(20);
    } while (result == BMCOCO_CAPTURE_PENDING);
    if (result == BMCOCO_CAPTURE_SAVED) {
      SendText(socket, 200, "OK", name);
    } else if (result == BMCOCO_CAPTURE_TIMED_OUT) {
      SendText(socket, 504, "Gateway Timeout",
               "screen capture timed out; check the Screen Captures list\n");
    } else {
      SendText(socket, 500, "Internal Server Error",
               "could not save the screen capture; see the emulator log\n");
    }
    return FALSE;
  }

  if (is_get) {
    const struct webui_asset *asset = FindAsset(target);
    if (asset != 0) {
      SendResponse(socket, 200, "OK", asset->content_type, asset->data,
                   asset->length);
      return FALSE;
    }
  }

  if (!is_get && !is_post) {
    SendText(socket, 405, "Method Not Allowed", "method not allowed\n");
    return FALSE;
  }

  SendText(socket, 404, "Not Found", "not found\n");
  return FALSE;
}

// Accepts connections and adds them to s_connections.
class CWebUiListenTask : public CTask {
public:
  explicit CWebUiListenTask(CNetSubSystem *network)
      : CTask(WEBUI_TASK_STACK), m_network(network) {
    SetName("webui-listen");
  }

  void Run(void) override {
    while (!m_network->IsRunning()) {
      CScheduler::Get()->Sleep(1);
    }

    CSocket listener(m_network, IPPROTO_TCP);
    u16 port = WEBUI_PORT;
    if (listener.Bind(port) < 0) {
      port = WEBUI_ALT_PORT;
      if (listener.Bind(port) < 0) {
        CLogger::Get()->Write(WEBUI_LOG, LogError,
                              "Cannot bind port %u or %u", (unsigned) WEBUI_PORT,
                              (unsigned) WEBUI_ALT_PORT);
        return;
      }
    }

    if (listener.Listen(WEBUI_LISTEN_BACKLOG) < 0) {
      CLogger::Get()->Write(WEBUI_LOG, LogError, "Cannot listen on port %u",
                            (unsigned) port);
      return;
    }

    CLogger::Get()->Write(WEBUI_LOG, LogNotice,
                          "Web UI listening on port %u", (unsigned) port);

    for (;;) {
      CIPAddress client_ip;
      u16 client_port;
      CSocket *connection = listener.Accept(&client_ip, &client_port);
      if (connection == 0) {
        CScheduler::Get()->MsSleep(50);
        continue;
      }
      if (g_webui_stop) {
        delete connection;
        break;
      }
      AddConnection(connection, client_ip, client_port);
    }

    // listener goes out of scope here, freeing the port.
    CLogger::Get()->Write(WEBUI_LOG, LogNotice, "Web UI stopped");
    s_started = FALSE;
  }

private:
  CNetSubSystem *m_network;
};

// Waits for a request on any of s_connections and answers it; closes the
// connections the browser has closed or that have been idle too long.
class CWebUiTask : public CTask {
public:
  CWebUiTask(void) : CTask(WEBUI_TASK_STACK) { SetName("webui"); }

  void Run(void) override {
    const u64 idle_limit = (u64) WEBUI_IDLE_MS * (CLOCKHZ / 1000);
    while (!g_webui_stop) {
      boolean answered = FALSE;
      for (unsigned i = 0; i < s_connection_count; i++) {
        TConnection &c = s_connections[i];
        int n = c.socket->Receive(s_first, sizeof(s_first) - 1, MSG_DONTWAIT);
        if (n == 0 && CTimer::GetClockTicks64() - c.since < idle_limit) {
          continue;
        }
        // A request, or a connection that is closed or idle too long: it
        // leaves the list, which may change while the request is answered.
        CSocket *socket = c.socket;
        CIPAddress ip;
        ip.Set(c.ip);
        u16 port = c.port;
        RemoveConnection(i);
        if (n > 0) {
          HandleConnection(socket, ip, port, s_first, (unsigned) n);
          answered = TRUE;
        }
        delete socket;
        break;
      }
      if (!answered) {
        CScheduler::Get()->MsSleep(WEBUI_POLL_MS);
      }
    }

    while (s_connection_count > 0) {
      delete s_connections[0].socket;
      RemoveConnection(0);
    }
  }
};

}  // namespace

void WebUiStart(CNetSubSystem *network, const char *pin) {
  if (s_started || network == 0) {
    return;
  }
  s_started = TRUE;
  s_pin[0] = '\0';
  if (pin != 0) {
    strncpy(s_pin, pin, sizeof(s_pin) - 1);
    s_pin[sizeof(s_pin) - 1] = '\0';
  }
  // Both register themselves with the scheduler.
  new CWebUiListenTask(network);
  new CWebUiTask();
}

#else  // no Circle networking on this machine build

void WebUiStart(CNetSubSystem *, const char *) {}

#endif
