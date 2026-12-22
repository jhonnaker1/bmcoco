//
// screen-captures.js - browse and manage PNG screen captures.
// Sources: BMA800XL's files.js, menu.js and the filesystem API in api.js.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Modified for BMCoco: its own names for the saved view and sort.
//

import { $, tableSort } from "./util.js";
import { listDir, downloadUrl, readFile, deleteFile } from "./api.js";
import { toggleMenu } from "./menu.js";
import { popupConfirm } from "./popup-dialog.js";

const FOLDER = "/screencaptures";
const PAGE_SIZE = 10;
const VIEW_STORE = "bmcoco.screenCaptures.view";
const { state: sort, init: initCaptureSort } = tableSort({
  view: "view-screen-captures",
  picker: "capture-sort",
  storageKey: "bmcoco.screenCaptures.sort",
  firstDir: { name: -1, mtime: -1 },
  initial: { key: "name", dir: -1 },
  onChange: () => {
    page = 0;
    render();
  },
});
let entries = [];
let page = 0;
let gallery = false;
let volume;
let listingRequest = 0;
let previewRequest = 0;
let previewUrl;
let previewAnchor;
const deleting = new Set();

function status(id, text, error = false) {
  const el = $(id);
  el.className = error ? "msg err" : "msg";
  el.textContent = text;
}

function clearPreview() {
  ++previewRequest;
  const image = $("capture-image");
  image.hidden = true;
  image.removeAttribute("src");
  if (previewUrl) {
    URL.revokeObjectURL(previewUrl);
    previewUrl = undefined;
  }
}

function closePreview() {
  const dialog = $("capture-preview");
  dialog.close();
}

function positionPreview() {
  const dialog = $("capture-preview");
  if (!dialog.open || !previewAnchor) return;
  const { x, y } = previewAnchor;
  const { width, height } = dialog.getBoundingClientRect();
  const { clientWidth, clientHeight } = document.documentElement;
  const gap = 8;
  const left = Math.max(gap, Math.min(x + gap, clientWidth - width - gap));
  let top = y + gap;
  if (top + height > clientHeight - gap && y - height - gap >= gap) {
    top = y - height - gap;
  }
  dialog.style.left = `${left}px`;
  dialog.style.top = `${Math.max(gap, Math.min(top, clientHeight - height - gap))}px`;
}

async function preview(entry, event) {
  clearPreview();
  const request = previewRequest;
  const dialog = $("capture-preview");
  const image = $("capture-image");
  const name = entry.name;
  const path = FOLDER + "/" + name;
  const download = $("capture-download");
  download.href = downloadUrl(volume, path);
  download.download = name;
  $("capture-preview-name").textContent = name;
  status("capture-preview-status", "Loading preview…");
  if (event.detail) {
    previewAnchor = { x: event.clientX, y: event.clientY };
  } else {
    const rect = event.currentTarget.getBoundingClientRect();
    previewAnchor = { x: rect.left, y: rect.top + rect.height / 2 };
  }
  dialog.showModal();
  positionPreview();
  try {
    const bytes = await readFile(volume, path);
    if (!dialog.open || request !== previewRequest) return;
    previewUrl = URL.createObjectURL(new Blob([bytes], { type: "image/png" }));
    image.src = previewUrl;
    await image.decode();
    if (!dialog.open || request !== previewRequest) return;
    image.alt = "Screen capture " + name;
    image.hidden = false;
    status("capture-preview-status", "");
    positionPreview();
  } catch (e) {
    if (!dialog.open || request !== previewRequest) return;
    if (previewUrl) {
      image.removeAttribute("src");
      URL.revokeObjectURL(previewUrl);
      previewUrl = undefined;
    }
    status("capture-preview-status", "Could not preview " + name + " — " + e.message, true);
    positionPreview();
  }
}

function render() {
  const { key, dir: direction } = sort;
  const sorted = entries.slice().sort((a, b) => {
    const byName = a.name.localeCompare(b.name);
    if (key === "name") return byName * direction;
    if (!a.mtime || !b.mtime) {
      if (a.mtime || b.mtime) return a.mtime ? -1 : 1;
      return byName * direction;
    }
    return (a.mtime.localeCompare(b.mtime) || byName) * direction;
  });
  $("capture-view-list").setAttribute("aria-pressed", String(!gallery));
  $("capture-view-gallery").setAttribute("aria-pressed", String(gallery));
  $("capture-list").hidden = gallery;
  $("capture-gallery").hidden = !gallery;
  $("capture-sort").classList.toggle("capture-sort-visible", gallery);
  if (gallery) {
    renderGallery(sorted);
  } else {
    $("capture-grid").replaceChildren();
    renderList(sorted);
  }
}

function setGallery(show) {
  if (gallery === show) return;
  gallery = show;
  try {
    localStorage.setItem(VIEW_STORE, show ? "gallery" : "list");
  } catch (e) {
    /* no storage */
  }
  render();
}

function captureDate(entry) {
  return entry.mtime ? entry.mtime.replace("T", " ") : "Unknown date";
}

function captureDownload(entry) {
  const link = document.createElement("a");
  link.href = downloadUrl(volume, FOLDER + "/" + entry.name);
  link.download = entry.name;
  link.textContent = "Download";
  link.setAttribute("aria-label", "Download " + entry.name);
  return link;
}

async function deleteCapture(entry) {
  const name = entry.name;
  if (deleting.has(name)) return;
  if (!(await popupConfirm({
    title: "Delete “" + name + "”?", text: "This cannot be undone.", ok: "Delete", danger: true,
  }))) return;
  if (deleting.has(name)) return;
  deleting.add(name);
  status("capture-status", "Deleting " + name + "…");
  try {
    await deleteFile(volume, FOLDER + "/" + name);
  } catch (e) {
    if (!$("view-screen-captures").hidden) {
      status("capture-status", "Could not delete " + name + " — " + e.message, true);
    }
    return;
  } finally {
    deleting.delete(name);
  }
  if (!$("view-screen-captures").hidden) loadCaptures(page);
}

function captureActions(entry) {
  const button = document.createElement("button");
  button.type = "button";
  button.className = "btn act-btn";
  button.textContent = "Actions ▾";
  button.setAttribute("aria-label", "Actions for " + entry.name);
  button.setAttribute("aria-haspopup", "menu");
  button.setAttribute("aria-expanded", "false");
  const actions = [{ label: "Download", href: downloadUrl(volume, FOLDER + "/" + entry.name) }];
  if (!entry.protected) {
    actions.push({ label: "Delete", danger: true, run: () => deleteCapture(entry) });
  }
  button.addEventListener("click", () => toggleMenu(button, actions));
  return button;
}

function previewButton(entry, className) {
  const button = document.createElement("button");
  button.type = "button";
  button.className = className;
  button.setAttribute("aria-label", "Preview " + entry.name);
  button.setAttribute("aria-haspopup", "dialog");
  button.addEventListener("click", (event) => preview(entry, event));
  return button;
}

function renderList(sorted) {
  const rows = document.createDocumentFragment();
  for (const entry of sorted) {
    const row = document.createElement("tr");
    const nameCell = row.insertCell();
    const button = previewButton(entry, "capture-name");
    button.textContent = entry.name;
    nameCell.append(button);
    const date = captureDate(entry);
    const mobileDate = document.createElement("div");
    mobileDate.className = "fmeta";
    mobileDate.textContent = date;
    nameCell.append(mobileDate);
    const dateCell = row.insertCell();
    dateCell.className = "col-mod";
    dateCell.textContent = date;
    const actions = row.insertCell();
    actions.className = "col-act";
    actions.append(captureActions(entry));
    rows.append(row);
  }
  $("capture-rows").replaceChildren(rows);
}

function renderGallery(sorted) {
  const count = Math.ceil(sorted.length / PAGE_SIZE);
  page = Math.max(0, Math.min(page, count - 1));
  $("capture-pages").hidden = count < 2;
  $("capture-prev").disabled = page === 0;
  $("capture-next").disabled = page + 1 >= count;
  $("capture-page").textContent = count ? `Page ${page + 1} of ${count}` : "";

  const cards = document.createDocumentFragment();
  for (const entry of sorted.slice(page * PAGE_SIZE, (page + 1) * PAGE_SIZE)) {
    const item = document.createElement("li");
    const button = previewButton(entry, "capture-thumbnail");
    const image = document.createElement("img");
    const name = document.createElement("div");
    const link = captureDownload(entry);
    link.className = "btn";
    image.alt = "";
    image.addEventListener("error", () => {
      const message = document.createElement("p");
      message.className = "msg err";
      message.textContent = "Could not load preview.";
      button.replaceWith(message);
    });
    image.src = link.href;
    name.textContent = entry.name;
    button.append(image);
    item.append(button, name);
    if (entry.mtime) {
      const time = document.createElement("time");
      time.dateTime = entry.mtime;
      time.textContent = captureDate(entry);
      item.append(time);
    }
    const actions = document.createElement("div");
    actions.className = "capture-card-actions";
    actions.append(link);
    if (!entry.protected) {
      const button = document.createElement("button");
      button.type = "button";
      button.className = "btn capture-delete";
      button.textContent = "Delete";
      button.setAttribute("aria-label", "Delete " + entry.name);
      button.addEventListener("click", () => deleteCapture(entry));
      actions.append(button);
    }
    item.append(actions);
    cards.append(item);
  }
  $("capture-grid").replaceChildren(cards);
}

export function showScreenCaptures() {
  return loadCaptures(0);
}

async function loadCaptures(nextPage) {
  const request = ++listingRequest;
  closePreview();
  entries = [];
  render();
  status("capture-status", "Loading screen captures…");
  try {
    const data = await listDir(null, FOLDER);
    if (request !== listingRequest) return;
    volume = data.vol;
    entries = data.entries.filter((e) => !e.dir && /\.png$/i.test(e.name));
    page = nextPage;
    render();
    status("capture-status", data.truncated ? "Only part of the folder is shown."
      : entries.length === 0 ? "No screen captures yet." : "");
  } catch (e) {
    if (request !== listingRequest) return;
    status("capture-status", e.status === 404 ? "No screen captures yet."
      : "Could not list screen captures — " + e.message, e.status !== 404);
  }
}

export function hideScreenCaptures() {
  ++listingRequest;
  closePreview();
  $("capture-grid").replaceChildren();
}

export function initScreenCaptures() {
  try {
    gallery = localStorage.getItem(VIEW_STORE) === "gallery";
  } catch (e) {
    /* no storage */
  }
  initCaptureSort();
  $("capture-refresh").addEventListener("click", showScreenCaptures);
  $("capture-view-list").addEventListener("click", () => setGallery(false));
  $("capture-view-gallery").addEventListener("click", () => setGallery(true));
  $("capture-prev").addEventListener("click", () => {
    --page;
    render();
  });
  $("capture-next").addEventListener("click", () => {
    ++page;
    render();
  });
  window.addEventListener("resize", positionPreview);
  const dialog = $("capture-preview");
  dialog.addEventListener("click", (event) => {
    if (event.target !== dialog) return;
    const { left, right, top, bottom } = dialog.getBoundingClientRect();
    if (event.clientX < left || event.clientX >= right ||
        event.clientY < top || event.clientY >= bottom) {
      closePreview();
    }
  });
  dialog.addEventListener("close", () => {
    if (!dialog.open) clearPreview();
  });
}
