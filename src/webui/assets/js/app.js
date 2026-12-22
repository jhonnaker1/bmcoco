//
// app.js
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
// Modified for BMA800XL from BMC64's src/webui/assets/js/app.js: without
// the Profiles and Update pages.
//
// Modified for BMCoco; the Screen Captures and Profiles pages are from
// BMA800XL.
//
// Entry point: wires the modules together and switches between views.
//
//   api.js        every /api/* call
//   util.js       DOM lookup, formatting, path helpers
//   machine.js    the running machine and what the web UI can do on it
//   dashboard.js  status polling, hardware / storage meters, reboot & reset
//   files.js      file browser (SD card and USB sticks)
//   profiles.js   what each profile sets up, and switching to one
//   screen-captures.js  screen capture list and preview
//   popup-dialog.js  every question the web UI asks
//   menu.js       pop-up menu for a file row's Actions button
//   editor.js     overlay editor for config files
//

import { $ } from "./util.js";
import { initDashboard, refreshVolumes, startStatusPolling } from "./dashboard.js";
import { initFiles, loadDir, filesHash, pathFromHash } from "./files.js";
import { initScreenCaptures, showScreenCaptures, hideScreenCaptures } from "./screen-captures.js";
import { initProfiles, loadProfiles } from "./profiles.js";
import { initEditor } from "./editor.js";
import { loadMachine } from "./machine.js";

function route() {
  const hash = location.hash || "#/dashboard";
  const view = hash.startsWith("#/files") ? "files"
             : hash === "#/profiles" ? "profiles"
             : hash === "#/screen-captures" ? "screen-captures" : "dashboard";
  $("view-dashboard").hidden = view !== "dashboard";
  $("view-files").hidden = view !== "files";
  $("view-profiles").hidden = view !== "profiles";
  $("view-screen-captures").hidden = view !== "screen-captures";
  if (view !== "screen-captures") hideScreenCaptures();
  $("fb-drop").hidden = view !== "files";

  document.querySelectorAll(".nav-item[data-view]").forEach((el) => {
    el.classList.toggle("active", el.dataset.view === view);
  });

  if (view === "files") {
    loadDir(pathFromHash());
  } else if (view === "screen-captures") {
    showScreenCaptures();
  } else if (view === "profiles") {
    loadProfiles();
  } else {
    refreshVolumes();
  }
}

initDashboard();
initFiles();
initScreenCaptures();
initProfiles();
initEditor();

$("qa-files").addEventListener("click", () => { location.hash = filesHash("/"); });
window.addEventListener("hashchange", route);

// The file actions depend on the machine, so know it before the first view.
await loadMachine();
route();
startStatusPolling();
