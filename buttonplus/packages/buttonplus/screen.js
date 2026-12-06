// Button+ web page addition (web_server js_include): above the entity list, a live drawing of
// the screens as Home Assistant fills them, the LEDs and backlights, the last button events,
// and the device's configuration. Everything comes from the page's own /events stream.
//
// Entities are keyed by name: "text/Bar 1 Left Label" becomes "bar_1_left_label".
// The drawing follows the lambdas in display.yaml and bar.yaml; change both together.
(() => {
  const S = {};          // key -> last state message
  const lastEvent = {};  // button key -> { type, at }
  const key = (id) => String(id || "").split("/").pop().toLowerCase().replace(/[^a-z0-9]+/g, "_").replace(/^_|_$/g, "");
  const txt = (k) => (S[k] && S[k].state != null ? String(S[k].state) : "");
  const FONT = "Roboto, 'Helvetica Neue', Arial, sans-serif";
  // The colours of base.yaml
  const ACCENT = "#F2C14E", ACCENT_DIM = "#7A6431", TEXT = "#FFFFFF", INFO = "#CCCCCC",
    OFF_VALUE = "#999999", OFF_LABEL = "#777777", OFF = "#666666", RULE = "#262626";
  // buttonplus::is_on in icons.h
  const OFF_WORDS = ["", "off", "uit", "closed", "dicht", "idle", "standby", "paused", "schedule", "eco", "-"];
  const isOn = (v) => !OFF_WORDS.includes(String(v).toLowerCase());

  // ---- page -------------------------------------------------------------------------
  const css = `
    #bp{font-family:${FONT};color:#ddd;background:#16181c;padding:16px 20px;border-bottom:1px solid #333}
    #bp h2{margin:0 0 12px;font-size:18px;font-weight:600;color:#fff}
    #bp .row{display:flex;flex-wrap:wrap;gap:24px;align-items:flex-start}
    #bp .dev{background:#2b2d31;border-radius:14px;padding:14px;display:flex;flex-direction:column;gap:10px;align-items:center}
    #bp canvas{display:block;border-radius:4px;background:#000;image-rendering:auto}
    #bp .bar{display:flex;gap:10px;align-items:center;position:relative;padding:10px 4px}
    #bp .led{width:12px;height:12px;border-radius:50%;background:#111;border:1px solid #444;box-shadow:none}
    #bp .ledcol{display:flex;flex-direction:column;gap:30px}
    #bp .btn{outline:3px solid transparent;transition:outline-color .2s}
    #bp .btn.hit{outline-color:${ACCENT}}
    #bp table{border-collapse:collapse;font-size:13px;min-width:320px}
    #bp td{padding:3px 10px 3px 0;vertical-align:top}
    #bp td:first-child{color:#999;white-space:nowrap}
    #bp .sub{font-size:12px;color:#888;margin-top:4px}
    #bp .ev{color:${ACCENT}}
    @media (prefers-color-scheme: light){#bp{background:#f3f3f3;color:#222;border-color:#ccc}#bp h2{color:#000}#bp .dev{background:#d9d9d9}}
  `;
  const root = document.createElement("div");
  root.id = "bp";
  root.innerHTML = `<style>${css}</style>
    <h2>Button+ <span id="bp-name"></span></h2>
    <div class="row">
      <div class="dev" id="bp-dev">
        <canvas id="bp-main" class="btn" width="320" height="240" style="width:320px;height:240px"></canvas>
        <div id="bp-bars"></div>
      </div>
      <div>
        <table id="bp-cfg"></table>
        <div class="sub">Screens drawn from the live entity states; the clock uses this browser's time.</div>
      </div>
    </div>`;
  const mount = () => document.body.insertBefore(root, document.body.firstChild);
  if (document.body) mount(); else document.addEventListener("DOMContentLoaded", mount);

  // ---- drawing ----------------------------------------------------------------------
  // weight: 400 regular, 500 medium (the Roboto weights of base.yaml)
  const font = (px, weight) => `${weight || 400} ${px}px ${FONT}`;
  // ESPHome prints from the top of the glyph box; textBaseline "top" is close enough
  const print = (c, x, y, px, weight, color, s, align) => {
    c.font = font(px, weight); c.fillStyle = color; c.textBaseline = "top"; c.textAlign = align || "left";
    c.fillText(s, x, y);
  };
  const dots = (c, x, y) => { c.fillStyle = ACCENT_DIM; for (let i = 0; i < 3; i++) { c.beginPath(); c.arc(x, y + i * 7, 2, 0, 7); c.fill(); } };

  // MDI icons from the same font version the firmware uses. The browser knows every MDI
  // name; the device only those in icons.h, so an icon drawn here may be missing there.
  const MDI = "https://cdn.jsdelivr.net/npm/@mdi/font@7.4.47";
  const glyphs = {};
  new FontFace("bp-mdi", `url(${MDI}/fonts/materialdesignicons-webfont.woff2)`).load()
    .then((f) => { document.fonts.add(f); return fetch(`${MDI}/css/materialdesignicons.min.css`); })
    .then((r) => r.text())
    .then((css) => {
      for (const m of css.matchAll(/\.mdi-([a-z0-9-]+)::?before\{content:"\\([0-9A-F]+)"\}/gi))
        glyphs[m[1]] = String.fromCodePoint(parseInt(m[2], 16));
      render();
    })
    .catch(() => {});  // no internet: screens without icons
  const glyph = (k) => glyphs[txt(k).replace(/^mdi:/, "")] || "";
  const icon = (c, x, y, px, color, g, align) => {
    c.font = `${px}px bp-mdi`; c.fillStyle = color; c.textBaseline = "top"; c.textAlign = align || "left";
    c.fillText(g, x, y);
  };

  // Backlight as the canvas opacity: off is not black on a real panel, so keep a hint
  const level = (k) => {
    const l = S[k];
    if (!l) return 1;
    if (l.state !== "ON") return 0.12;
    return Math.max(0.25, (l.brightness == null ? 255 : l.brightness) / 255);
  };

  function drawMain() {
    const cv = document.getElementById("bp-main"); if (!cv) return;
    const c = cv.getContext("2d"), W = 320;
    c.fillStyle = "#000"; c.fillRect(0, 0, W, 240);
    dots(c, 7, 195); dots(c, W - 7, 195);
    // The device shows its IP only for 30 s after boot; the table below always has it
    const now = new Date(), p = (n) => String(n).padStart(2, "0");
    print(c, W / 2, 22, 84, 400, TEXT, `${p(now.getHours())}:${p(now.getMinutes())}`, "center");
    const date = `${now.toLocaleDateString("en-GB", { weekday: "long" })} ${now.getDate()} ${now.toLocaleDateString("en-GB", { month: "long" })}`;
    print(c, W / 2, 116, 14, 400, ACCENT, date, "center");
    // Sensor values on one centred line: icon, value, gap, icon, value
    const parts = [1, 2].map((n) => ({ g: glyph(`info_${n}_icon`), v: txt(`info_${n}_value`) })).filter((q) => q.v);
    c.font = font(18, 500);
    const vw = parts.map((q) => c.measureText(q.v).width);
    c.font = "17px bp-mdi";
    const iw = parts.map((q) => (q.g ? c.measureText(q.g).width + 5 : 0));
    let x = (W - parts.reduce((s, q, i) => s + iw[i] + vw[i] + (i ? 24 : 0), 0)) / 2;
    parts.forEach((q, i) => {
      if (i) x += 24;
      if (q.g) icon(c, x, 148, 17, ACCENT, q.g);
      x += iw[i];
      print(c, x, 147, 18, 500, INFO, q.v);
      x += vw[i];
    });
    c.fillStyle = RULE; c.fillRect(20, 176, W - 40, 1);
    const button = (left, slot) => {
      const v = txt(`${slot}_value`), on = isOn(v), g = glyph(`${slot}_icon`);
      const edge = left ? 20 : W - 20, align = left ? "left" : "right";
      let tx = edge;
      if (g) { icon(c, edge, 192, 22, on ? ACCENT : OFF, g, align); tx += left ? 30 : -30; }
      print(c, tx, 187, 14, 400, on ? ACCENT : OFF_LABEL, txt(`${slot}_label`), align);
      print(c, tx, 206, 16, 500, on ? TEXT : OFF_VALUE, v, align);
    };
    button(true, "display_left"); button(false, "display_right");
    cv.style.opacity = level("display_backlight");
  }

  function drawBar(n, side) {
    const cv = document.getElementById(`bp-bar${n}-${side}`); if (!cv) return;
    const c = cv.getContext("2d");
    c.fillStyle = "#000"; c.fillRect(0, 0, 160, 80);
    const left = side === "left", cx = left ? 88 : 72;
    dots(c, left ? 6 : 153, 33);
    const v = txt(`bar_${n}_${side}_value`), on = isOn(v);
    const g = glyph(`bar_${n}_${side}_icon`), y = g ? 36 : 20;
    if (g) icon(c, cx, 8, 22, on ? ACCENT : OFF, g, "center");
    print(c, cx, y, 14, 400, on ? ACCENT : OFF_LABEL, txt(`bar_${n}_${side}_label`), "center");
    print(c, cx, y + 18, 16, 500, on ? TEXT : OFF_VALUE, v, "center");
    if (on) { c.fillStyle = ACCENT; c.fillRect(cx - 14, 76, 28, 3); }
    cv.style.opacity = level("bar_backlight");
  }

  function ledColor(k) {
    const l = S[k];
    if (!l || l.state !== "ON") return null;
    const col = l.color || { r: 255, g: 255, b: 255 }, a = (l.brightness == null ? 255 : l.brightness) / 255;
    return `rgba(${col.r},${col.g},${col.b},${Math.max(0.35, a)})`;
  }
  function paintLed(el, k) {
    const c = ledColor(k);
    el.style.background = c || "#111";
    el.style.boxShadow = c ? `0 0 10px ${c}` : "none";
    el.title = `${k.replace(/_/g, " ")}: ${S[k] ? S[k].state : "?"}`;
  }

  // Bars appear as soon as their entities do
  const bars = () => [...new Set(Object.keys(S).map((k) => (k.match(/^bar_(\d+)_/) || [])[1]).filter(Boolean))].sort((a, b) => a - b);
  function ensureBars() {
    const box = document.getElementById("bp-bars"); if (!box) return;
    for (const n of bars()) {
      if (document.getElementById(`bp-bar${n}`)) continue;
      const el = document.createElement("div");
      el.className = "bar"; el.id = `bp-bar${n}`;
      el.innerHTML = `
        <div class="ledcol"><div class="led" data-led="bar_${n}_left_led_wall"></div><div class="led" data-led="bar_${n}_left_led_front"></div></div>
        <canvas id="bp-bar${n}-left" class="btn" width="160" height="80" style="width:160px;height:80px"></canvas>
        <canvas id="bp-bar${n}-right" class="btn" width="160" height="80" style="width:160px;height:80px"></canvas>
        <div class="ledcol"><div class="led" data-led="bar_${n}_right_led_wall"></div><div class="led" data-led="bar_${n}_right_led_front"></div></div>`;
      box.appendChild(el);
    }
  }

  function drawConfig() {
    const t = document.getElementById("bp-cfg"); if (!t) return;
    const rows = [];
    const esc = (s) => String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;");
    const add = (k, v, html) => rows.push(`<tr><td>${esc(k)}</td><td>${html ? v : esc(v)}</td></tr>`);
    for (const k of Object.keys(S).filter((k) => k.startsWith("module_")).sort()) add(S[k].name || k, txt(k));
    add("IP address", txt("ip_address") || "?");
    add("Temperature (STS35)", txt("temperature") || "?");
    add("WiFi signal", txt("wifi_signal") || "?");
    add("Bars", bars().length);
    for (const k of ["display_backlight", "bar_backlight"]) {
      const l = S[k]; if (l) add(l.name || k, l.state === "ON" ? `on, ${Math.round((l.brightness ?? 255) / 2.55)}%` : "off");
    }
    const btns = Object.keys(S).filter((k) => S[k].event_types || S[k].event_type !== undefined);
    for (const k of btns.sort()) {
      const e = lastEvent[k];
      add(`Button ${S[k].name || k}`, e ? `<span class="ev">${esc(e.type)}</span> at ${e.at.toLocaleTimeString()}` : "no press yet", true);
    }
    t.innerHTML = rows.join("");
  }

  function flash(k) {
    const target = k.startsWith("display_") ? "bp-main" : k.replace(/^bar_(\d+)_(left|right)$/, "bp-bar$1-$2");
    const el = document.getElementById(target); if (!el) return;
    el.classList.add("hit"); setTimeout(() => el.classList.remove("hit"), 600);
  }

  let queued = false;
  function render() {
    if (queued) return; queued = true;
    requestAnimationFrame(() => {
      queued = false;
      ensureBars(); drawMain();
      for (const n of bars()) { drawBar(n, "left"); drawBar(n, "right"); }
      document.querySelectorAll("#bp .led").forEach((el) => paintLed(el, el.dataset.led));
      drawConfig();
    });
  }

  // ---- data -------------------------------------------------------------------------
  // Fonts may load after the first draw
  if (document.fonts) document.fonts.ready.then(render);
  setInterval(render, 15000);  // clock

  // Never open a stream of our own. Each /events stream holds one of the device's few
  // sockets for good, and a second one per open tab has hung the device. Instead, listen
  // in on the stream the ESPHome page keeps in window.source, and take the states it has
  // already received from its entity table. This script runs after the page's own (it
  // is loaded as a module), so check every second for the stream, and for a new one
  // after the page reconnects.
  let attached = null;
  setInterval(() => {
    const table = document.querySelector("esp-app")?.shadowRoot?.querySelector("esp-entity-table");
    if (table && Array.isArray(table.entities) && !Object.keys(S).length) {
      for (const d of table.entities) { const k = key(d.id); if (k) S[k] = Object.assign({}, d); }
      const t = document.querySelector("esp-app")?.config?.title;
      const n = document.getElementById("bp-name"); if (n && t) n.textContent = `· ${t}`;
      render();
    }
    if (window.source instanceof EventSource && window.source !== attached) {
      attached = window.source;
      attached.addEventListener("state", onState);
    }
  }, 1000);

  function onState(e) {
    let d; try { d = JSON.parse(e.data); } catch (_) { return; }
    const k = key(d.id); if (!k) return;
    const isEvent = String(d.id).startsWith("event/"), seen = k in S;
    // State messages without detail leave out name and the list of event types: keep earlier ones
    S[k] = Object.assign({}, S[k], d);
    if (isEvent) {
      S[k].event_types = S[k].event_types || ["press", "double_press", "long_press"];
      // The first message replays the last event from before the page opened: not a press now
      if (seen && d.event_type) { lastEvent[k] = { type: d.event_type, at: new Date() }; flash(k); }
    }
    render();
  }
})();
