// Plugin Soundboard pour AmpliGame D6 : appelle l'API locale du logiciel Soundboard.
// Aucune dépendance : WebSocket global (Node >= 22) ou module "ws" si présent, et http intégré.
"use strict";

const http = require("http");

const PLAY = "com.multitonic.soundboard.play";
const STOP = "com.multitonic.soundboard.stop";

function arg(name) {
  const i = process.argv.indexOf(name);
  return i >= 0 ? process.argv[i + 1] : undefined;
}
const port = arg("-port");
const pluginUUID = arg("-pluginUUID");
const registerEvent = arg("-registerEvent");

let ws = null;
const contexts = new Map(); // context -> { action, settings }

function send(obj) {
  if (ws && ws.readyState === 1) ws.send(JSON.stringify(obj));
}
function log(message) {
  send({ event: "logMessage", payload: { message: String(message) } });
}

// POST sur l'API du Soundboard ; rappelle cb(ok, texte)
function api(settings, path, params, cb) {
  const sbPort = parseInt(settings.port, 10) || 8765;
  const qs = new URLSearchParams(params).toString();
  const req = http.request(
    { host: "127.0.0.1", port: sbPort, method: "POST", path: path + (qs ? "?" + qs : ""), timeout: 3000 },
    (res) => {
      let data = "";
      res.on("data", (d) => (data += d));
      res.on("end", () => cb(res.statusCode === 200, data));
    }
  );
  req.on("timeout", () => req.destroy(new Error("timeout")));
  req.on("error", (e) => { log("Soundboard injoignable : " + e.message); cb(false, ""); });
  req.end();
}

function applyTitle(context, action, settings) {
  if (action !== PLAY) return;
  const title = settings.label || settings.sound || "";
  if (title) send({ event: "setTitle", context, payload: { title, target: 0 } });
}

function onMessage(raw) {
  let m;
  try { m = JSON.parse(raw); } catch { return; }
  const ctx = m.context;
  switch (m.event) {
    case "willAppear":
    case "didReceiveSettings": {
      const s = (m.payload && m.payload.settings) || {};
      contexts.set(ctx, { action: m.action, settings: s });
      applyTitle(ctx, m.action, s);
      break;
    }
    case "willDisappear":
      contexts.delete(ctx);
      break;
    case "keyDown": {
      const s = (m.payload && m.payload.settings) || (contexts.get(ctx) || {}).settings || {};
      const done = (ok) => send({ event: ok ? "showOk" : "showAlert", context: ctx });
      if (m.action === STOP) {
        api(s, "/api/stop", {}, done);
      } else if (m.action === PLAY) {
        if (!s.sound) return done(false);
        api(s, "/api/play", { name: s.sound, mode: s.mode || "restart" }, done);
      }
      break;
    }
    default:
      break;
  }
}

function start() {
  if (!port || !pluginUUID || !registerEvent) {
    console.error("Lancé sans arguments d'hôte (-port -pluginUUID -registerEvent).");
    process.exit(1);
  }
  const WS = typeof WebSocket !== "undefined" ? WebSocket : require("ws");
  ws = new WS("ws://127.0.0.1:" + port);
  if (ws.addEventListener) {
    ws.addEventListener("open", () => send({ event: registerEvent, uuid: pluginUUID }));
    ws.addEventListener("message", (ev) => onMessage(typeof ev.data === "string" ? ev.data : String(ev.data)));
    ws.addEventListener("close", () => process.exit(0));
  } else {
    ws.on("open", () => send({ event: registerEvent, uuid: pluginUUID }));
    ws.on("message", (d) => onMessage(d.toString()));
    ws.on("close", () => process.exit(0));
  }
}

start();
