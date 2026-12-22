//
// dashboard.js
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
// Modified for BMA800XL from BMC64's src/webui/assets/js/dashboard.js:
// BMA800XL's name and version, the running profile's name only; a storage
// bar for each USB stick; the Media card (from BMC64's Drives card): the
// Atari's drives D1: to D8:, cartridge, cassette and hard disk.
//
// Modified for BMCoco: the Media card shows the CoCo's drives 0 to 3,
// cartridge, cassette and hard disks 0 and 1.
//
// Dashboard view and the Pi/system controls: status polling, hardware and
// storage meters, what is in the machine, and the reboot / shut down / hard
// reset / disable-web-UI actions.
//

import { $, fmtUptime, fmtKB } from "./util.js";
import * as api from "./api.js";
import { machineDisplayName, setMachine } from "./machine.js";
import { popupConfirm } from "./popup-dialog.js";

// ---- status polling (polite: back off on failure, pause when hidden) ----

const POLL_OK_MS = 5000;
const POLL_FAIL_MS = 12000;
let pollTimer = null;
let rebooting = false;
// Set once a shut down has been sent; the page then stays offline.
let shutDown = false;

function setConn(ok, text) {
  $("sys-dot").className = "dot " + (ok ? "ok" : "bad");
  $("sys-state").textContent = text || (ok ? "System Online" : "Offline");
}

function renderTemp(t) {
  const wrap = $("d-tempmeter");
  if (t == null || isNaN(Number(t))) { wrap.hidden = true; return; }
  t = Number(t);
  const cls = t >= 80 ? "v-bad" : t >= 70 ? "v-warn" : "v-ok";
  const val = $("d-temp");
  val.textContent = t.toFixed(1) + " °C";
  val.className = cls;
  const bar = $("d-temp-bar");
  bar.style.width = Math.max(0, Math.min(100, ((t - 30) / 60) * 100)) + "%";
  bar.style.background =
    t >= 80 ? "var(--red)" : t >= 70 ? "var(--amber)" : "var(--green)";
  wrap.hidden = false;
}

// Raspberry Pi get_throttled bits. Bits 0-3 are the current state; bits
// 16-19 latch "has happened since boot" and only clear on reboot, so
// each is shown on its own row rather than mixed into the live value.
const BIT_UNDERVOLT_NOW = 1 << 0;
const BIT_FREQ_CAP_NOW = 1 << 1;
const BIT_THROTTLED_NOW = 1 << 2;
const BIT_SOFT_TEMP_NOW = 1 << 3;
const BIT_UNDERVOLT_EVER = 1 << 16;
const BIT_FREQ_CAP_EVER = 1 << 17;
const BIT_THROTTLED_EVER = 1 << 18;
const BIT_SOFT_TEMP_EVER = 1 << 19;

// el gets "Yes (<detail>)" / "No"; bad rows use `cls`, "No" is always ok.
function yesNo(id, bad, cls, hex, detail) {
  const el = $(id);
  el.textContent = bad ? ("Yes" + (detail ? " — " + detail : "")) : "No";
  el.className = bad ? cls : "v-ok";
  el.title = "get_throttled: 0x" + hex;
}

function renderThermalFlags(raw) {
  const ids = ["d-uv", "d-uv-boot", "d-thr", "d-thr-boot"];
  if (raw == null) {
    ids.forEach((id) => { const e = $(id); e.textContent = "—"; e.className = ""; e.title = ""; });
    return;
  }
  const b = Number(raw) >>> 0;
  const hex = b.toString(16);

  yesNo("d-uv", b & BIT_UNDERVOLT_NOW, "v-bad", hex);
  yesNo("d-uv-boot", b & BIT_UNDERVOLT_EVER, "v-warn", hex);

  let detail = "";
  if (!(b & BIT_THROTTLED_NOW) && (b & BIT_FREQ_CAP_NOW)) detail = "turbo capped";
  else if (!(b & BIT_THROTTLED_NOW) && (b & BIT_SOFT_TEMP_NOW)) detail = "1.2 GHz, warm";
  yesNo("d-thr", b & (BIT_THROTTLED_NOW | BIT_FREQ_CAP_NOW | BIT_SOFT_TEMP_NOW),
        (b & BIT_THROTTLED_NOW) ? "v-bad" : "v-warn", hex, detail);

  yesNo("d-thr-boot",
        b & (BIT_THROTTLED_EVER | BIT_FREQ_CAP_EVER | BIT_SOFT_TEMP_EVER),
        "v-warn", hex);
}

function scheduleStatus(ms) {
  clearTimeout(pollTimer);
  pollTimer = null;
  if (document.hidden) return;
  pollTimer = setTimeout(pollStatus, ms);
}

async function pollStatus() {
  let ok = false;
  try {
    const s = await api.getStatus();
    ok = true;

    $("sc-uptime").textContent = fmtUptime(s.uptime_secs);
    $("sc-ip").textContent = s.ip || "—";
    $("sc-ver").textContent = s.version ? "v" + s.version : "—";

    renderTemp(s.soc_temp_c);
    renderThermalFlags(s.throttled);

    $("i-host").textContent = s.hostname || "—";
    $("i-ip").textContent = s.ip || "—";
    setMachine(s);
    $("i-machine").textContent = s.machine ? machineDisplayName() : "—";
    $("qa-reset-sub").textContent = "Reset the " + machineDisplayName();
    $("i-model").textContent = s.model || "—";
    $("i-net").textContent = s.net_text || ("status " + s.net_status);
    $("i-ver").textContent = s.version
      ? "BMCoco " + s.version + (s.git ? " (" + s.git + ")" : "") : "—";
    $("i-uptime").textContent = fmtUptime(s.uptime_secs);
    renderMedia(s);

    if (rebooting) {
      rebooting = false;
      $("action-msg").className = "msg";
      $("action-msg").textContent = "BMCoco is back online.";
      $("qa-reboot").disabled = false;
      $("nav-reboot").disabled = false;
    }
  } catch (e) {
    if (e.status === 401) {
      setConn(false, "Locked");
      $("action-msg").className = "msg err";
      $("action-msg").textContent =
        "Authentication required. Reload the page and enter the Web UI PIN.";
      clearTimeout(pollTimer);
      pollTimer = null;
      return;
    }
    /* otherwise keep last known values */
  }
  setConn(ok);
  scheduleStatus(ok ? POLL_OK_MS : POLL_FAIL_MS);
}

export function startStatusPolling() {
  pollStatus();
}

// Poll again shortly, to show the result of a queued request.
export function pollStatusSoon() {
  scheduleStatus(800);
}

// ---- media ----

// The image's name, and where it is ("SD:/disks/games.dsk") for its title.
function imageName(image) {
  return image && image.path ? image.path.split("/").pop() : "";
}
function imageWhere(image) {
  return (image.vol ? image.vol + ":" : "") + image.path;
}

// One row: label, image name (or `none`) with any `tags` ({text, cls})
// after it, and a button, or an empty cell. `button` is {text, title, ask,
// run, done}: "ask" asks first and resolves with TRUE to go on.
function mediaRow(box, label, image, none, button, tags = []) {
  const unit = document.createElement("span");
  unit.className = "unit";
  unit.textContent = label;
  const img = document.createElement("span");
  const name = imageName(image);
  img.className = "img" + (name ? "" : " empty");
  img.textContent = name || none;
  if (name) img.title = imageWhere(image);
  for (const tag of tags) {
    const t = document.createElement("span");
    t.className = "tag " + (tag.cls || "");
    t.textContent = tag.text;
    img.append(" ", t);
  }
  box.append(unit, img);
  if (button) {
    const b = document.createElement("button");
    b.className = "btn";
    b.textContent = button.text;
    b.title = button.title;
    b.addEventListener("click", async () => {
      if (button.ask && !(await button.ask())) return;
      mediaRequest(b, button.run, button.done);
    });
    box.appendChild(b);
  } else {
    box.appendChild(document.createElement("span"));
  }
}

function mediaMsg(text, err) {
  $("media-msg").className = "msg" + (err ? " err" : "");
  $("media-msg").textContent = text;
}

// Sends one request; the next status shows its result.
async function mediaRequest(button, run, done) {
  button.disabled = true;
  try {
    await run();
    mediaMsg(done);
  } catch (e) {
    mediaMsg(e.message, true);
    button.disabled = false;
    return;
  }
  pollStatusSoon();
}

// Drives 0 to 3, the cartridge, the cassette and hard disks 0 and 1, from
// "drives", "cart", "cassette" and "hard_disks" in /api/status (left out
// by devices too old to have them, which hides the card).
function renderMedia(s) {
  const card = $("media-card");
  card.hidden = !Array.isArray(s.drives);
  if (card.hidden) return;
  const box = $("media-list");
  box.textContent = "";

  for (const d of s.drives) {
    const label = "Drive " + d.unit;
    const name = imageName(d);
    mediaRow(box, label, d, "empty", name && {
      text: "Eject", title: "Eject " + name + " from " + label.toLowerCase(),
      run: () => api.detachDisk(d.unit), done: "Ejected " + name + " from " + label.toLowerCase() + ".",
    });
  }

  const cart = s.cart || {};
  mediaRow(box, "Cartridge", null, cart.name || "none", cart.name && {
    text: "Unplug", title: "Unplug " + cart.name,
    ask: () => popupConfirm({
      title: "Unplug " + cart.name + "?",
      text: "The machine restarts without it, and it stays out after a reboot.",
      ok: "Unplug",
    }),
    run: () => api.detachCart(), done: "Unplugged " + cart.name + ".",
  });

  const tape = s.cassette || {};
  const tapeName = imageName(tape);
  mediaRow(box, "Cassette", tape, "none", tapeName && {
    text: "Eject", title: "Eject " + tapeName,
    run: () => api.detachTape(), done: "Ejected " + tapeName + ".",
  });

  for (const h of s.hard_disks || []) {
    const label = "Hard disk " + h.unit;
    const name = imageName(h);
    const tags = name && h.interface ? [{ text: h.interface, cls: "kind" }] : [];
    mediaRow(box, label, h, "none", name && {
      text: "Eject", title: "Eject " + name + " from " + label.toLowerCase(),
      run: () => api.detachHardDisk(h.unit), done: "Ejected " + name + " from " + label.toLowerCase() + ".",
    }, tags);
  }
}

// A storage bar for the SD card and each USB stick plugged in.
export async function refreshVolumes() {
  const box = $("d-storage");
  let volumes;
  try {
    volumes = (await api.getVolumes()).volumes || [];
  } catch (e) {
    volumes = [];
  }
  box.textContent = "";
  for (const v of volumes) {
    if (!v.total_kb) continue;
    const meter = document.createElement("div");
    meter.className = "meter";
    const top = document.createElement("div");
    top.className = "meter-top";
    const label = document.createElement("span");
    label.textContent = (v.kind === "sdcard" ? "SD" : v.id) + " storage";
    const text = document.createElement("span");
    text.textContent = fmtKB(v.free_kb) + " free of " + fmtKB(v.total_kb);
    top.append(label, text);
    const bar = document.createElement("div");
    bar.className = "bar";
    const fill = document.createElement("div");
    fill.className = "bar-fill";
    const pct = Math.min(100, Math.round(((v.total_kb - v.free_kb) / v.total_kb) * 100));
    fill.style.width = pct + "%";
    bar.appendChild(fill);
    meter.append(top, bar);
    box.appendChild(meter);
  }
}

// ---- power / web UI actions ----

// Send the reboot command without asking; the caller has already confirmed.
export async function rebootNow() {
  rebooting = true;
  $("qa-reboot").disabled = true;
  $("nav-reboot").disabled = true;
  $("action-msg").className = "msg";
  $("action-msg").textContent = "Sending reboot command…";
  try {
    await api.reboot();
  } catch (e) {
    /* the connection usually drops as it reboots; that is expected */
  }
  $("action-msg").textContent = "BMCoco is rebooting. This page will reconnect automatically.";
  scheduleStatus(POLL_FAIL_MS);
}

async function doReboot() {
  if (!(await popupConfirm({
    title: "Reboot BMCoco now?",
    text: "Any unsaved emulator state will be lost.",
    ok: "Reboot",
  }))) return;
  await rebootNow();
}

async function doShutdown() {
  if (!(await popupConfirm({
    title: "Shut down BMCoco now?",
    text: "Disk images are saved first. Any other unsaved emulator state is lost, " +
          "and BMCoco stays off until its power is switched off and on again.",
    ok: "Shut down",
    danger: true,
  }))) return;
  for (const id of ["qa-shutdown", "nav-shutdown", "qa-reboot", "nav-reboot"]) {
    $(id).disabled = true;
  }
  $("action-msg").className = "msg";
  $("action-msg").textContent = "Sending shut down command…";
  try {
    await api.shutdown();
  } catch (e) {
    if (e.status) {
      $("action-msg").className = "msg err";
      $("action-msg").textContent = "Could not shut down — " + e.message;
      for (const id of ["qa-shutdown", "nav-shutdown", "qa-reboot", "nav-reboot"]) {
        $(id).disabled = false;
      }
      return;
    }
    /* no answer: the connection dropped as it went down */
  }
  shutDown = true;
  clearTimeout(pollTimer);
  pollTimer = null;
  setConn(false, "Off");
  $("action-msg").textContent =
    "BMCoco is shutting down. Once its screen goes blank it is safe to " +
    "remove power. Reload this page after switching it on again.";
}

async function doHardReset() {
  if (!(await popupConfirm({ title: "Hard reset the emulated machine now?", ok: "Hard reset" }))) return;
  $("qa-reset").disabled = true;
  $("action-msg").className = "msg";
  $("action-msg").textContent = "Sending hard reset…";
  try {
    await api.hardReset();
    $("action-msg").textContent = "Machine reset.";
  } catch (e) {
    $("action-msg").className = "msg err";
    $("action-msg").textContent = "Hard reset failed — " + e.message;
  }
  $("qa-reset").disabled = false;
}

async function disableWebUi() {
  if (!(await popupConfirm({
    title: "Disable the Web UI now?",
    text: "The server stops immediately. It starts again after the next reboot " +
          "unless you also turn it off in the Network menu.",
    ok: "Disable",
    danger: true,
  }))) return;
  $("qa-disable").disabled = true;
  $("action-msg").className = "msg";
  $("action-msg").textContent = "Stopping the Web UI…";
  try {
    await api.disableWebUi();
  } catch (e) {
    $("action-msg").className = "msg err";
    $("action-msg").textContent = "Could not stop the Web UI — " + e.message;
    $("qa-disable").disabled = false;
    return;
  }
  clearTimeout(pollTimer);
  pollTimer = null;
  setConn(false, "Stopped");
  $("action-msg").textContent =
    "Web UI stopped. This page is now offline; it returns after the next " +
    "reboot unless disabled in the Network menu.";
}

async function takeScreenCapture() {
  const button = $("qa-capture");
  const message = $("action-msg");
  button.disabled = true;
  message.className = "msg";
  message.textContent = "Taking screen capture…";
  try {
    const name = await api.takeScreenCapture();
    const link = document.createElement("a");
    link.href = "#/screen-captures";
    link.textContent = "Screen Captures";
    message.replaceChildren("Saved " + name + ". View ", link, ".");
  } catch (e) {
    message.className = "msg err";
    message.textContent = "Screen capture failed — " + e.message;
  } finally {
    button.disabled = false;
  }
}

export function initDashboard() {
  $("qa-reboot").addEventListener("click", doReboot);
  $("nav-reboot").addEventListener("click", doReboot);
  $("qa-shutdown").addEventListener("click", doShutdown);
  $("nav-shutdown").addEventListener("click", doShutdown);
  $("qa-reset").addEventListener("click", doHardReset);
  $("qa-capture").addEventListener("click", takeScreenCapture);
  $("qa-disable").addEventListener("click", disableWebUi);

  document.addEventListener("visibilitychange", () => {
    if (document.hidden) { clearTimeout(pollTimer); pollTimer = null; }
    else if (!shutDown) pollStatus();
  });
}
