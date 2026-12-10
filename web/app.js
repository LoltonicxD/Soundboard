"use strict";

// ---- Encodage WAV 16 bits stéréo (utilisé aussi dans les tests Node) ----
function encodeWav(L, R, rate) {
  const n = L.length;
  const buf = new ArrayBuffer(44 + n * 4);
  const v = new DataView(buf);
  const str = (o, s) => { for (let i = 0; i < s.length; i++) v.setUint8(o + i, s.charCodeAt(i)); };
  str(0, "RIFF"); v.setUint32(4, 36 + n * 4, true); str(8, "WAVE"); str(12, "fmt ");
  v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 2, true);
  v.setUint32(24, rate, true); v.setUint32(28, rate * 4, true); v.setUint16(32, 4, true); v.setUint16(34, 16, true);
  str(36, "data"); v.setUint32(40, n * 4, true);
  let o = 44;
  const clip = (x) => { x = Math.max(-1, Math.min(1, x)); return Math.round(x * 32767); };
  for (let i = 0; i < n; i++) { v.setInt16(o, clip(L[i]), true); v.setInt16(o + 2, clip(R[i]), true); o += 4; }
  return buf;
}

if (typeof module !== "undefined") module.exports = { encodeWav };

if (typeof document !== "undefined") {
  const $ = (id) => document.getElementById(id);
  const post = async (path, params = {}, body) => {
    const qs = new URLSearchParams(params).toString();
    const r = await fetch(path + (qs ? "?" + qs : ""), { method: "POST", body });
    const j = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(j.error || r.statusText);
    return j;
  };
  const say = (m, bad) => { $("status").textContent = m; $("status").style.color = bad ? "#ff7b7b" : ""; };

  async function fileToWav(file) {
    const ab = await file.arrayBuffer();
    const ctx = new (window.AudioContext || window.webkitAudioContext)();
    let buf;
    try { buf = await ctx.decodeAudioData(ab); } finally { ctx.close(); }
    const off = new OfflineAudioContext(2, Math.max(1, Math.ceil(buf.duration * 48000)), 48000);
    const src = off.createBufferSource();
    src.buffer = buf; src.connect(off.destination); src.start();
    const r = await off.startRendering();
    return encodeWav(r.getChannelData(0), r.getChannelData(1), 48000);
  }

  async function addFiles(files) {
    for (const f of files) {
      const name = f.name.replace(/\.[^.]+$/, "");
      try {
        say("Import de « " + f.name + " »…");
        const wav = await fileToWav(f);
        await post("/api/upload", { name }, wav);
        say("« " + name + " » ajouté.");
      } catch (e) {
        say("Échec pour « " + f.name + " » : " + e.message, true);
      }
    }
    refresh(true);
  }

  let sig = "", busy = false;
  const fmt = (s) => s.toFixed(1) + " s";

  function fillSelect(sel, devices, current, emptyLabel) {
    const opts = [["", emptyLabel], ...devices.map((d) => [d, d])];
    if (current && !devices.includes(current)) opts.push([current, current + " (introuvable)"]);
    sel.innerHTML = "";
    for (const [v, t] of opts) { const o = document.createElement("option"); o.value = v; o.textContent = t; sel.appendChild(o); }
    sel.value = current;
  }

  function render(st, force) {
    const s = JSON.stringify([st.sounds.map((x) => x.name), st.devices, st.output.device, st.monitor.device]);
    if (force || s !== sig) {
      sig = s;
      fillSelect($("output"), st.devices, st.output.device, "(Périphérique par défaut)");
      fillSelect($("monitor"), st.devices, st.monitor.device, "(Désactivé)");
      const grid = $("grid");
      grid.innerHTML = "";
      for (const snd of st.sounds) {
        const c = document.createElement("div");
        c.className = "card"; c.dataset.name = snd.name;
        const b = document.createElement("button");
        b.className = "play"; b.textContent = snd.name;
        b.onclick = () => post("/api/play", { name: snd.name, mode: "restart" }).then(() => refresh()).catch((e) => say(e.message, true));
        const meta = document.createElement("div");
        meta.className = "meta";
        const dur = document.createElement("span"); dur.textContent = fmt(snd.seconds);
        const act = document.createElement("span");
        const stop = document.createElement("button"); stop.className = "small"; stop.textContent = "Stop";
        stop.onclick = () => post("/api/stop", { name: snd.name }).then(() => refresh());
        const del = document.createElement("button"); del.className = "small"; del.textContent = "Suppr.";
        del.onclick = () => { if (confirm("Supprimer « " + snd.name + " » ?")) post("/api/delete", { name: snd.name }).then(() => refresh(true)); };
        act.append(stop, " ", del);
        meta.append(dur, act);
        const r = document.createElement("input");
        r.type = "range"; r.min = 0; r.max = 150; r.value = Math.round(snd.volume * 100); r.title = "Volume du son";
        r.onchange = () => post("/api/volume", { name: snd.name, v: r.value / 100 });
        c.append(b, meta, r);
        grid.appendChild(c);
      }
    }
    for (const el of document.querySelectorAll(".card")) {
      const snd = st.sounds.find((x) => x.name === el.dataset.name);
      el.classList.toggle("playing", !!(snd && snd.playing));
    }
    const setv = (id, vid, v) => { if (document.activeElement !== $(id)) { $(id).value = Math.round(v * 100); } $(vid).textContent = Math.round(v * 100) + "%"; };
    setv("outVol", "outVolV", st.output.volume);
    setv("monVol", "monVolV", st.monitor.volume);
    $("outErr").textContent = st.output.error ? "Erreur : " + st.output.error : "";
    $("monErr").textContent = st.monitor.error ? "Erreur : " + st.monitor.error : "";
  }

  async function refresh(force) {
    if (busy) return;
    busy = true;
    try { render(await (await fetch("/api/state")).json(), force); }
    catch (e) { say("Le programme ne répond plus.", true); }
    finally { busy = false; }
  }

  $("file").onchange = (e) => { addFiles([...e.target.files]); e.target.value = ""; };
  $("stopAll").onclick = () => post("/api/stop").then(() => refresh());
  $("output").onchange = (e) => post("/api/config", { output: e.target.value }).then(() => refresh(true));
  $("monitor").onchange = (e) => post("/api/config", { monitor: e.target.value }).then(() => refresh(true));
  $("outVol").oninput = (e) => { $("outVolV").textContent = e.target.value + "%"; };
  $("outVol").onchange = (e) => post("/api/config", { volume: e.target.value / 100 });
  $("monVol").oninput = (e) => { $("monVolV").textContent = e.target.value + "%"; };
  $("monVol").onchange = (e) => post("/api/config", { monitorVolume: e.target.value / 100 });

  const drop = $("drop");
  for (const t of ["dragenter", "dragover"]) document.addEventListener(t, (e) => { e.preventDefault(); drop.classList.add("over"); });
  for (const t of ["dragleave", "drop"]) document.addEventListener(t, (e) => { e.preventDefault(); drop.classList.remove("over"); });
  document.addEventListener("drop", (e) => { if (e.dataTransfer && e.dataTransfer.files.length) addFiles([...e.dataTransfer.files]); });

  refresh(true);
  setInterval(() => refresh(), 700);
}
