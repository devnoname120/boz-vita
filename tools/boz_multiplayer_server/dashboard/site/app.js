"use strict";

const REFRESH_MS = 15000;
const SVG = "http://www.w3.org/2000/svg";
const PLATFORMS = { vita: "PS Vita", ios: "iPhone or iPad", android: "Android", portmaster: "Handheld (PortMaster)" };
const ACTIVITIES = { online: "Not in a room", waiting: "In a room", playing: "Playing" };
const OUTDATED = "This player needs to update to the latest online patches, or their version will stop working in the future.";
const byId = (id) => document.getElementById(id);

// Names come from the players, so they are only ever added as text.
function element(tag, className, ...children) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  node.append(...children);
  return node;
}

function svgIcon(symbol, className) {
  const icon = document.createElementNS(SVG, "svg");
  icon.setAttribute("class", className);
  const use = document.createElementNS(SVG, "use");
  use.setAttribute("href", `#${symbol}`);
  icon.append(use);
  return icon;
}

function platformIcon(platform) {
  if (!Object.hasOwn(PLATFORMS, platform ?? "")) return element("span", "platform");
  const icon = svgIcon(platform, "platform");
  icon.setAttribute("role", "img");
  const title = document.createElementNS(SVG, "title");
  title.textContent = PLATFORMS[platform];
  icon.prepend(title);
  return icon;
}

// A button, so that a tap or the keyboard also opens the explanation.
function playerName(player) {
  const name = element("span", "name", player.name);
  if (player.outdated) {
    const icon = svgIcon("warning", "");
    icon.setAttribute("aria-hidden", "true");
    const warning = element("button", "warning", icon, element("span", "tip", OUTDATED));
    warning.type = "button";
    name.append(" ", warning);
  }
  return name;
}

function duration(since, now) {
  const minutes = Math.max(0, Math.floor((now - Date.parse(since)) / 60000));
  if (minutes < 1) return "just now";
  if (minutes < 60) return `${minutes} min`;
  return `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

function seat(player, role) {
  return element("li", "", platformIcon(player.platform), playerName(player), element("span", "role", role));
}

function roomCard(room, now) {
  const seats = element("ul", "seats", seat(room.host, "Host"));
  for (const guest of room.guests.slice(0, room.maxPlayers - 1)) seats.append(seat(guest, ""));
  while (seats.children.length < room.maxPlayers) {
    const taken = seats.children.length < room.players;
    // The game always publishes one player, so a running match can have more.
    const label = taken ? "Unknown player" : room.inProgress ? "Open or unknown" : "Open";
    seats.append(element("li", "empty", platformIcon(), label));
  }
  const state = room.inProgress ? "Playing" : "Waiting";
  const time = duration(room.since, now);
  const count = room.inProgress && room.players < room.maxPlayers
    ? `At least ${room.players} ${room.players === 1 ? "player" : "players"}`
    : `${room.players} of ${room.maxPlayers} players`;
  return element("article", room.inProgress ? "room playing" : "room",
    element("header", "", element("h3", "", room.map), element("span", "state", state)),
    element("p", "meta", `${count}, ${time === "just now" ? time : `for ${time}`}`),
    seats);
}

function playerRow(player, now) {
  return element("li", "", platformIcon(player.platform), playerName(player),
    element("span", "detail", ACTIVITIES[player.activity] ?? ""),
    element("span", "detail time", duration(player.since, now)));
}

function server(name, online) {
  return element("li", online ? "" : "down", `${name} ${online ? "online" : "offline"}`);
}

function show(status, now) {
  const servers = [server("Game server", true)];
  if (typeof status.secondaryOnline === "boolean") servers.push(server("Secondary server", status.secondaryOnline));
  byId("servers").replaceChildren(...servers);
  byId("room-count").textContent = status.rooms.length;
  byId("player-count").textContent = status.players.length;
  byId("rooms").replaceChildren(...(status.rooms.length
    ? status.rooms.map((room) => roomCard(room, now))
    : [element("p", "quiet", "No rooms are open. Host a game to start one.")]));
  byId("players").replaceChildren(...(status.players.length
    ? status.players.map((player) => playerRow(player, now))
    : [element("li", "quiet", element("span"), "Nobody is online.")]));
  byId("updated").textContent = `Updated at ${new Date(status.updatedAt).toLocaleTimeString()}. Refreshes every 15 seconds.`;
  byId("notice").hidden = true;
  byId("content").hidden = false;
  document.title = `${status.players.length} online | BOZ Online`;
}

function showOffline() {
  byId("servers").replaceChildren(server("Game server", false));
  byId("notice").textContent = "The game server is not responding. This page keeps checking.";
  byId("notice").hidden = false;
  byId("content").hidden = true;
  byId("updated").textContent = "";
  document.title = "BOZ Online";
}

async function refresh() {
  try {
    const response = await fetch("status.json", { cache: "no-cache", signal: AbortSignal.timeout(10000) });
    if (response.status === 404) return showOffline();
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const status = await response.json();
    // Compare with the web server's clock, because the visitor's may be wrong.
    const now = Date.parse(response.headers.get("Date")) || Date.now();
    if (now - Date.parse(status.updatedAt) > 4 * REFRESH_MS) return showOffline();
    show(status, now);
  } catch {
    byId("notice").textContent = "Could not load the latest status. Trying again soon.";
    byId("notice").hidden = false;
  }
}

refresh();
setInterval(() => { if (!document.hidden) refresh(); }, REFRESH_MS);
document.addEventListener("visibilitychange", () => { if (!document.hidden) refresh(); });
