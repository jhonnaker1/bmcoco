//
// webui_media.cpp - the web UI's media endpoints: what is in the
// machine's drives, cartridge slot, cassette recorder and hard disks, and
// inserting and ejecting.
//
// BMA800XL - A bare metal Atari 800XL emulator for Raspberry Pi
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
// Adapted from BMC64's src/webui/webui_fs.cpp (WebUiFsDriveUnit,
// WebUiFsDriveAttach, AppendTo, AppendImageFields, WebUiFsDrivesJson,
// WebUiFsCartJson): drives D1: to D8: instead of 8 to 11, with their
// state, and switching one off; the cartridge's type; the cassette; the
// hard disk; the record comes from the emulator through
// src/port/media_request.h.
//
// Modified for BMCoco: the CoCo's drives 0 to 3, the cartridge's name, the
// cassette, and hard disks 0 and 1 on the cartridge that has them, through
// src/port/web_requests.h.
//

#include "webui_media.h"
#include "webui.h"

#if BMC64_WEBUI

#include "webui_fs.h"
#include "webui_http.h"

#include <circle/sched/scheduler.h>
#include <circle/timer.h>
#include <circle/types.h>

#include <stdio.h>
#include <string.h>

#include "../port/web_requests.h"

// Implemented in src/network.cpp.
extern "C" const char *circle_get_disk_volume(void);

namespace {

// How long GET /api/status waits for the emulator's record: it answers at
// the end of its frame. After that the last record is used.
const unsigned WEBUI_MEDIA_WAIT_MS = 250;

// Large: kept off the task's stack. One request is handled at a time.
struct bmcoco_media s_media;

// Appends text to out[*used..size). FALSE if it doesn't fit.
boolean AppendTo(const char *text, char *out, unsigned size, unsigned *used) {
  int n = snprintf(out + *used, size - *used, "%s", text);
  if (n < 0 || (unsigned) n >= size - *used) return FALSE;
  *used += (unsigned) n;
  return TRUE;
}

// Appends "vol":"SD","path":"/disks/x.dsk" for a path as the emulator
// holds it ("SD:/disks/x.dsk"; one with no volume is on the card), or empty
// strings for "".
boolean AppendImageFields(const char *name, char *out, unsigned size,
                          unsigned *used) {
  char vol[24] = "";
  const char *path = name;
  const char *colon = strchr(name, ':');
  const char *slash = strchr(name, '/');
  if (colon != 0 && (slash == 0 || colon < slash) &&
      (unsigned) (colon - name) < sizeof(vol)) {
    memcpy(vol, name, (unsigned) (colon - name));
    vol[colon - name] = '\0';
    path = colon + 1;
  } else if (name[0] != '\0') {
    strncpy(vol, circle_get_disk_volume(), sizeof(vol) - 1);
    vol[sizeof(vol) - 1] = '\0';
  }
  return AppendTo("\"vol\":", out, size, used) &&
         WebUiFsJsonString(vol, out, size, used) &&
         AppendTo(",\"path\":", out, size, used) &&
         WebUiFsJsonString(path, out, size, used);
}

// The unit query parameter, 0 to count - 1, or -1 if missing or out of
// range.
int Unit(const char *query, int count) {
  char text[4];
  if (!webhttp::QueryParam(query, "unit", text, sizeof(text))) return -1;
  if (text[0] < '0' || text[0] > '9' || text[1] != '\0') return -1;
  int unit = text[0] - '0';
  return unit < count ? unit : -1;
}

// Answers a request the emulator was given: 202, or 503 if its queue was
// full.
void SendQueued(CSocket *socket, int queued) {
  if (!queued) {
    webhttp::SendText(socket, 503, "Service Unavailable",
                      "too many media requests waiting\n");
    return;
  }
  const char *ok = "{\"ok\":true}";
  webhttp::SendResponse(socket, 202, "Accepted", "application/json", ok,
                        (unsigned) strlen(ok));
}

}  // namespace

int WebUiMediaJson(char *out, unsigned size) {
  unsigned ticket = bmcoco_request_media();
  const u64 start = CTimer::GetClockTicks64();
  while (!bmcoco_media_get(ticket, &s_media) &&
         CTimer::GetClockTicks64() - start < WEBUI_MEDIA_WAIT_MS * (CLOCKHZ / 1000)) {
    CScheduler::Get()->MsSleep(2);
  }

  unsigned used = 0;
  if (!AppendTo("\"drives\":[", out, size, &used)) return -1;
  for (int i = 0; i < BMCOCO_MEDIA_DRIVES; i++) {
    char start_text[24];
    snprintf(start_text, sizeof(start_text), "%s{\"unit\":%d,",
             i == 0 ? "" : ",", i);
    if (!AppendTo(start_text, out, size, &used) ||
        !AppendImageFields(s_media.drive[i], out, size, &used) ||
        !AppendTo("}", out, size, &used)) {
      return -1;
    }
  }
  if (!AppendTo("],\"cart\":{\"name\":", out, size, &used) ||
      !WebUiFsJsonString(s_media.cart, out, size, &used) ||
      !AppendTo(",", out, size, &used) ||
      !AppendImageFields(s_media.cart_file, out, size, &used) ||
      !AppendTo("},\"cassette\":{", out, size, &used) ||
      !AppendImageFields(s_media.cassette, out, size, &used) ||
      !AppendTo("},\"hard_disks\":[", out, size, &used)) {
    return -1;
  }
  for (int i = 0; i < BMCOCO_MEDIA_HARD_DISKS; i++) {
    char start_text[40];
    snprintf(start_text, sizeof(start_text), "%s{\"unit\":%d,\"interface\":",
             i == 0 ? "" : ",", i);
    if (!AppendTo(start_text, out, size, &used) ||
        !WebUiFsJsonString(s_media.hard_disk_interface, out, size, &used) ||
        !AppendTo(",", out, size, &used) ||
        !AppendImageFields(s_media.hard_disk[i], out, size, &used) ||
        !AppendTo("}", out, size, &used)) {
      return -1;
    }
  }
  if (!AppendTo("]", out, size, &used)) return -1;
  return (int) used;
}

void WebUiMediaDriveAttach(CSocket *socket, const char *query) {
  int unit = Unit(query, BMCOCO_MEDIA_DRIVES);
  if (unit < 0) {
    webhttp::SendText(socket, 400, "Bad Request", "unit must be 0 to 3\n");
    return;
  }
  char volume_path[BMCOCO_MEDIA_PATH_MAX];
  if (!WebUiFsResolveFile(socket, query, volume_path, sizeof(volume_path))) {
    return;
  }
  // The emulator decides whether it is a disk image it can use; "drives" in
  // /api/status shows whether it went in.
  SendQueued(socket, bmcoco_request_disk_insert(unit, volume_path));
}

void WebUiMediaDriveDetach(CSocket *socket, const char *query) {
  int unit = Unit(query, BMCOCO_MEDIA_DRIVES);
  if (unit < 0) {
    webhttp::SendText(socket, 400, "Bad Request", "unit must be 0 to 3\n");
    return;
  }
  SendQueued(socket, bmcoco_request_disk_eject(unit));
}

void WebUiMediaCartDetach(CSocket *socket) {
  SendQueued(socket, bmcoco_request_cart_eject());
}

void WebUiMediaTapeAttach(CSocket *socket, const char *query) {
  char volume_path[BMCOCO_MEDIA_PATH_MAX];
  if (!WebUiFsResolveFile(socket, query, volume_path, sizeof(volume_path))) {
    return;
  }
  SendQueued(socket, bmcoco_request_tape_insert(volume_path));
}

void WebUiMediaTapeDetach(CSocket *socket) {
  SendQueued(socket, bmcoco_request_tape_eject());
}

void WebUiMediaHardDiskAttach(CSocket *socket, const char *query) {
  int unit = Unit(query, BMCOCO_MEDIA_HARD_DISKS);
  if (unit < 0) {
    webhttp::SendText(socket, 400, "Bad Request", "unit must be 0 or 1\n");
    return;
  }
  char volume_path[BMCOCO_MEDIA_PATH_MAX];
  if (!WebUiFsResolveFile(socket, query, volume_path, sizeof(volume_path))) {
    return;
  }
  SendQueued(socket, bmcoco_request_hard_disk_insert(unit, volume_path));
}

void WebUiMediaHardDiskDetach(CSocket *socket, const char *query) {
  int unit = Unit(query, BMCOCO_MEDIA_HARD_DISKS);
  if (unit < 0) {
    webhttp::SendText(socket, 400, "Bad Request", "unit must be 0 or 1\n");
    return;
  }
  SendQueued(socket, bmcoco_request_hard_disk_eject(unit));
}

#endif  // BMC64_WEBUI
