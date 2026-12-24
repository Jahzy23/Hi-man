"use strict";
const $ = (s, el = document) => el.querySelector(s);
const view = $("#view");
let state = null;

// ---- helpers ---------------------------------------------------------------
const esc = v => String(v ?? "").replace(/[&<>"']/g, c => `&#${c.charCodeAt(0)};`);
const usd = (v, digits = 2) => v == null ? "–" : v.toLocaleString("en-US", { style: "currency", currency: "USD", minimumFractionDigits: digits, maximumFractionDigits: digits });
const signed = v => v == null ? "–" : (v > 0 ? "+" : "") + usd(v);
const pct = v => v == null ? "–" : (v > 0 ? "+" : "") + (v * 100).toFixed(1) + "%";
const tone = v => v == null || Math.abs(v) < 0.0005 ? "" : v > 0 ? "up" : "down";
const qty = v => v.toLocaleString("en-US", { maximumFractionDigits: 4 });
const compact = v => v >= 1e6 ? `$${+(v / 1e6).toFixed(1)}M` : `$${Math.round(v / 1e3)}K`;
const amount = t => t.amount_lo == null ? "–" : t.amount_hi == null ? `over ${compact(t.amount_lo)}` : t.amount_lo === t.amount_hi ? usd(t.amount_lo, 0) : `${compact(t.amount_lo)} – ${compact(t.amount_hi)}`;
const day = s => new Date(s.slice(0, 10) + "T12:00:00").toLocaleDateString("en-US", { month: "short", day: "numeric", year: "numeric" });
const MODES = { watch: "Watch only", manual: "Ask me first", auto: "Copy automatically" };
const SOURCES = { house: "House", senate: "Senate", oge: "White House" };

function toast(text) {
  const t = $("#toast");
  t.textContent = text;
  t.hidden = false;
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => { t.hidden = true; }, 6000);
}

async function api(path, body) {
  const r = await fetch("/api/" + path, body === undefined ? {} : { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });
  const data = await r.json();
  if (!r.ok) throw new Error(data.error);
  return data;
}

/** Runs a user action with its button disabled, reports failure, then refreshes. */
async function act(button, fn, done) {
  button.disabled = true;
  try {
    const result = await fn();
    const text = typeof done === "function" ? done(result) : done;
    if (text) toast(text);
  } catch (e) { toast(e.message); }
  button.disabled = false;
  await refresh();
  await render();
}

const table = (head, rows) => `<div class="scroll"><table><thead><tr>${head.map(h => `<th class="${h.startsWith("#") ? "num" : ""}">${h.replace("#", "")}</th>`).join("")}</tr></thead><tbody>${rows.join("")}</tbody></table></div>`;
const empty = text => `<p class="empty">${text}</p>`;
const figures = items => `<dl class="figures">${items.map(([k, v, note, cls]) => `<div><dt>${k}</dt><dd class="${cls || ""}">${v}${note ? `<small>${note}</small>` : ""}</dd></div>`).join("")}</dl>`;

// ---- header ------------------------------------------------------------------
async function refresh() {
  try { state = await api("state"); } catch (e) { $("#sync").textContent = "App not responding"; return; }
  const p = state.progress;
  $("#sync").textContent = p.running ? `${p.step[0].toUpperCase()}${p.step.slice(1)}…` : p.finished ? `Last checked ${new Date(p.finished).toLocaleTimeString([], { hour: "numeric", minute: "2-digit" })}` : "Not checked yet";
  $("#sync-now").disabled = p.running;
  $("#broker").textContent = state.broker.label;
  $("#broker").classList.toggle("live", state.broker.live);
  $("#pause").textContent = state.settings.paused ? "Resume trading" : "Pause trading";
}

// ---- portfolio -----------------------------------------------------------------
function portfolio() {
  const s = state, errors = [s.broker.error && `Broker: ${s.broker.error}`, ...s.progress.errors].filter(Boolean);
  const signal = x => `<tr>
    <td><button class="link" data-person="${x.person_id}">${esc(x.person)}</button></td>
    <td>${x.side === "buy" ? "Buy" : x.fraction === 1 ? "Sell all" : "Sell half"} <strong>${esc(x.ticker)}</strong>${x.reason ? `<span class="sub">${esc(x.reason)}</span>` : ""}</td>
    <td class="num">${x.disclosed_mid ? "≈ " + compact(x.disclosed_mid) : "–"}</td>
    <td class="date">${day(x.trade_date)}</td><td class="date"><a href="${esc(x.url)}" target="_blank" rel="noopener">${day(x.filed_date)}</a></td>
    <td class="actions"><button class="primary" data-approve="${x.id}">Place order</button> <button data-skip="${x.id}">Skip</button></td></tr>`;
  const position = x => {
    const gain = x.value == null ? null : x.value - x.cost;
    return `<tr><td><strong>${esc(x.ticker)}</strong></td><td>${esc(x.person)}</td><td class="num">${qty(x.qty)}</td><td class="num">${usd(x.cost)}</td>
      <td class="num">${usd(x.value)}</td><td class="num ${tone(gain)}">${signed(gain)}<span class="sub">${gain == null ? "" : pct(gain / x.cost)}</span></td></tr>`;
  };
  const order = x => `<tr><td class="date">${new Date(x.created).toLocaleString([], { dateStyle: "medium", timeStyle: "short" })}</td>
    <td>${x.side === "buy" ? "Buy" : "Sell"} <strong>${esc(x.ticker)}</strong></td><td>${esc(x.person)}</td>
    <td class="num">${x.filled_qty ? `${qty(x.filled_qty)} at ${usd(x.filled_price)}` : x.notional ? usd(x.notional) : qty(x.qty)}</td>
    <td>${{ filled: "Filled", open: "Waiting at broker", submitting: "Unconfirmed", failed: "Failed" }[x.status]}${x.error ? `<span class="sub">${esc(x.error)}</span>` : ""}</td></tr>`;
  const total = s.unrealized + s.realized;
  view.innerHTML = `
    ${s.settings.paused ? `<p class="notice">Trading is paused. New signals still collect here, but no order is placed.</p>` : ""}
    ${errors.length ? `<details class="notice"><summary>${errors.length} problem${errors.length > 1 ? "s" : ""} at the last check</summary>${errors.map(e => `<div>${esc(e)}</div>`).join("")}</details>` : ""}
    ${figures([["Account value", usd(s.account.equity)], ["Cash", usd(s.account.cash)],
      ["In copied positions", usd(s.value), s.all_priced ? "" : "some prices missing"],
      ["Copy profit", signed(total), `${signed(s.realized)} already realized`, tone(total)]])}
    <h2>Waiting for you<small>${s.pending || ""}</small></h2>
    ${s.signals.length ? table(["Trader", "Action", "#Their size", "Traded", "Disclosed", ""], s.signals.map(signal))
      : empty(s.follows.length ? "Nothing to decide. New disclosures from traders you copy appear here." : `You aren't copying anyone yet. <a href="#traders">Choose traders</a>`)}
    <h2>Positions</h2>
    ${s.positions.length ? table(["Ticker", "Copied from", "#Shares", "#Cost", "#Value", "#Profit"], s.positions.map(position)) : empty("No positions yet.")}
    <h2>Orders</h2>
    ${s.orders.length ? table(["Placed", "Order", "Copied from", "#Filled", "Status"], s.orders.map(order)) : empty("No orders yet.")}`;
}

// ---- traders ---------------------------------------------------------------------
async function traders() {
  const rows = await api("leaderboard");
  const max = Math.max(0.01, ...rows.map(r => Math.abs(r.return ?? 0)));
  const bar = v => v == null ? "" : `<div class="bar" aria-hidden="true"><i class="${v >= 0 ? "pos" : "neg"}" style="width:${Math.abs(v) / max * 100}%"></i></div>`;
  view.innerHTML = `
    <form class="row" id="find" role="search"><label>Find a trader<input type="search" id="q" placeholder="Pelosi, Trump, Tuberville" autocomplete="off"></label></form>
    <div id="found"></div>
    <h2>Ranked by what copying them returned</h2>
    <p class="hint">Assumes the same dollar amount in each disclosed buy, bought at the first close after the filing became public and sold when they disclosed selling. SPY is the same money put into the S&amp;P 500 on the same days. Past results only.</p>
    ${rows.length ? table(["Trader", "", "#Copy return", "", "#SPY", "#Buys counted", "Last filing", "Status"], rows.map(r => `<tr>
      <td><button class="link" data-person="${r.id}">${esc(r.name)}</button></td><td>${SOURCES[r.source]}${r.detail ? `<span class="sub">${esc(r.detail)}</span>` : ""}</td>
      <td class="num ${tone(r.return)}">${pct(r.return)}</td><td>${bar(r.return)}</td><td class="num">${pct(r.benchmark)}</td>
      <td class="num">${r.buys ?? "–"}${r.unpriced ? `<span class="sub">${r.unpriced} without price</span>` : ""}</td>
      <td class="date">${day(r.last_filed)}</td><td>${MODES[r.mode] || "Not followed"}</td></tr>`))
      : empty("No trades loaded yet. Find a trader above and follow them, or load everyone in Settings.")}`;
  const search = async () => {
    const q = $("#q").value.trim();
    if (q.length < 2) { $("#found").innerHTML = ""; return; }
    const people = await api("people?q=" + encodeURIComponent(q));
    if ($("#q")?.value.trim() !== q) return;
    $("#found").innerHTML = people.length ? table(["Trader", "", "#Filings", ""], people.map(p => `<tr><td><button class="link" data-person="${p.id}">${esc(p.name)}</button></td>
      <td>${SOURCES[p.source]} ${esc(p.detail)}</td><td class="num">${p.filings}</td><td>${MODES[p.mode] || "Not followed"}</td></tr>`))
      : empty(state.progress.finished ? "No one with that name has filed a trade report in the loaded period." : "The list of filers is still loading. Try again in a minute.");
  };
  $("#q").addEventListener("input", search);
  $("#find").addEventListener("submit", e => e.preventDefault());
}

// ---- one trader ----------------------------------------------------------------------
async function trader(id) {
  const [p, trades] = await Promise.all([api("person/" + id), api("trades?person=" + id)]);
  const f = p.follow || { ...p.defaults, mode: "manual" }, c = p.copy;
  const waiting = p.filings.filter(x => x.status === "pending").length, unreadable = p.filings.filter(x => x.status === "unreadable");
  const notes = p.filings.filter(x => x.status === "parsed" && x.note);
  view.innerHTML = `
    <h2>${esc(p.name)}<small>${SOURCES[p.source]} ${esc(p.detail)}</small></h2>
    ${c ? figures([["Copy return", pct(c.return), `${c.buys} buys`, tone(c.return)], ["Same money in SPY", pct(c.benchmark)],
      ["Priced on their trade dates", pct(p.own_return), "before the disclosure delay"], ["Filings loaded", p.filings.length - waiting, waiting ? `${waiting} not read yet` : ""]])
      : empty(waiting ? (p.follow ? `${waiting} filings are queued for reading.` : `${waiting} filings found. Follow to load the trades.`) : "No priced stock purchases in the loaded period.")}
    ${c ? `<h2>Profit from putting $1,000 into each buy</h2><div class="chart" id="chart"></div>` : ""}
    <h2>${p.follow ? "Copy settings" : "Follow"}</h2>
    <form id="follow">
      <div class="row">
        <label>When they disclose a trade<select name="mode">${Object.entries(MODES).map(([k, v]) => `<option value="${k}" ${k === f.mode ? "selected" : ""}>${v}</option>`).join("")}</select></label>
        <label>Size each buy by<select name="sizing"><option value="fixed" ${f.sizing === "fixed" ? "selected" : ""}>Dollars</option><option value="percent" ${f.sizing === "percent" ? "selected" : ""}>% of their amount</option></select></label>
        <label>Amount<input type="number" name="amount" step="any" min="0" required value="${f.amount}"></label>
      </div>
      <label class="check"><input type="checkbox" name="copy_sells" ${f.copy_sells ? "checked" : ""}>Sell when they sell</label>
      <label class="check"><input type="checkbox" name="calls_as_stock" ${f.calls_as_stock ? "checked" : ""}>Buy shares when they buy call options</label>
      <p class="hint">Only filings published after you start copying create orders. A partial sale, or one whose size isn't stated, sells half of what you copied. Puts and bonds are never copied.</p>
      <div class="row"><button class="primary">${p.follow ? "Save" : "Follow"}</button>${p.follow ? `<button type="button" id="unfollow">Stop following</button>` : ""}</div>
    </form>
    ${unreadable.length ? `<details class="notice"><summary>${unreadable.length} filing${unreadable.length > 1 ? "s" : ""} could not be read</summary>${unreadable.map(x => `<div><a href="${esc(x.url)}" target="_blank" rel="noopener">${day(x.filed_date)}</a>: ${esc(x.note)}</div>`).join("")}</details>` : ""}
    ${notes.length ? `<details class="notice"><summary>These filings are scans, so check a trade against the original before copying it</summary>${notes.map(x => `<div><a href="${esc(x.url)}" target="_blank" rel="noopener">${day(x.filed_date)}</a>: ${esc(x.note)}</div>`).join("")}</details>` : ""}
    <h2>Disclosed trades</h2><div id="list"></div>`;
  if (c) chart($("#chart"), c.curve);
  tradeList($("#list"), trades, "person=" + id, false);
  $("#follow").addEventListener("submit", e => {
    e.preventDefault();
    const d = new FormData(e.target);
    act(e.submitter, () => api(`person/${id}/follow`, { mode: d.get("mode"), sizing: d.get("sizing"), amount: Number(d.get("amount")), copy_sells: d.has("copy_sells") ? 1 : 0, calls_as_stock: d.has("calls_as_stock") ? 1 : 0 }), "Saved");
  });
  $("#unfollow")?.addEventListener("click", e => act(e.target, () => api(`person/${id}/unfollow`, {}), "Stopped following. Existing positions are unchanged."));
}

function tradeList(el, first, query, showPerson) {
  const row = t => `<tr>${showPerson ? `<td><button class="link" data-person="${t.person_id}">${esc(t.person)}</button></td>` : ""}
    <td>${{ buy: "Bought", sell: "Sold", exchange: "Exchanged" }[t.side]}${t.side === "sell" && t.extent === "partial" ? " part" : ""} <strong>${esc(t.ticker || "")}</strong>${t.asset_type === "option" ? ` ${esc(t.option_type || "")} options` : ""}
      <span class="sub">${esc(t.asset)}${t.comment ? `. ${esc(t.comment)}` : ""}</span></td>
    <td class="num">${amount(t)}</td><td class="date">${day(t.trade_date)}</td>
    <td class="date"><a href="${esc(t.url)}" target="_blank" rel="noopener">${day(t.filed_date)}</a><span class="sub">${Math.round((new Date(t.filed_date) - new Date(t.trade_date)) / 864e5)} days later</span></td>
    <td class="actions">${t.signal === "ordered" || t.signal === "ordering" ? "Copied" : t.signal === "pending" ? "In queue" : t.copyable ? `<button data-queue="${t.id}">Copy</button>` : ""}</td></tr>`;
  el.innerHTML = first.length ? table([...(showPerson ? ["Trader"] : []), "Trade", "#Amount", "Traded", "Disclosed", ""], first.map(row)) + `<div class="row"></div>` : empty("No trades to show.");
  let offset = first.length;
  if (first.length === 100) {
    const more = document.createElement("button");
    more.textContent = "Show more";
    more.onclick = async () => {
      const next = await api(`trades?${query}&offset=${offset}`);
      offset += next.length;
      $("tbody", el).insertAdjacentHTML("beforeend", next.map(row).join(""));
      if (next.length < 100) more.remove();
    };
    $(".row", el).append(more);
  }
}

function chart(el, curve) {
  const W = el.clientWidth - 32, H = 280, left = 62, right = 12, top = 12, bottom = 26;
  const values = curve.flatMap(c => [c[1], c[2]]).concat(0);
  const lo = Math.min(...values), hi = Math.max(...values), raw = (hi - lo || 1) / 4;
  const mag = 10 ** Math.floor(Math.log10(raw)), step = [1, 2, 5, 10].map(k => k * mag).find(k => k >= raw);
  const y0 = Math.floor(lo / step) * step, y1 = Math.ceil(hi / step) * step || step;
  const x = i => left + (W - left - right) * (curve.length > 1 ? i / (curve.length - 1) : 0);
  const y = v => top + (H - top - bottom) * (1 - (v - y0) / (y1 - y0));
  const path = k => curve.map((c, i) => `${i ? "L" : "M"}${x(i).toFixed(1)},${y(c[k]).toFixed(1)}`).join("");
  const ticks = [];
  for (let v = y0; v <= y1 + step / 2; v += step) ticks.push(v);
  const n = Math.min(5, curve.length), labels = [...Array(n).keys()].map(k => Math.round(k * (curve.length - 1) / Math.max(1, n - 1)));
  const spanDays = (new Date(curve.at(-1)[0]) - new Date(curve[0][0])) / 864e5;
  const tick = spanDays > 180 ? { month: "short", year: "numeric" } : { month: "short", day: "numeric" };
  el.innerHTML = `<div class="legend"><span style="--c:var(--series-1)">Copying</span><span style="--c:var(--series-2)">Same money in SPY</span></div>
    <svg viewBox="0 0 ${W} ${H}" role="img" aria-label="Copying ended at ${usd(curve.at(-1)[1], 0)} profit, SPY at ${usd(curve.at(-1)[2], 0)}">
    ${ticks.map(v => `<line x1="${left}" x2="${W - right}" y1="${y(v)}" y2="${y(v)}" stroke="var(${Math.abs(v) < step / 2 ? "--axis" : "--line"})"/><text x="${left - 8}" y="${y(v) + 4}" text-anchor="end">${usd(Math.abs(v) < step / 2 ? 0 : v, 0)}</text>`).join("")}
    ${labels.map((i, k) => `<text x="${x(i)}" y="${H - 6}" text-anchor="${k === 0 ? "start" : k === n - 1 ? "end" : "middle"}">${new Date(curve[i][0] + "T12:00").toLocaleDateString("en-US", tick)}</text>`).join("")}
    <path d="${path(2)}" fill="none" stroke="var(--series-2)" stroke-width="2" stroke-linejoin="round"/>
    <path d="${path(1)}" fill="none" stroke="var(--series-1)" stroke-width="2" stroke-linejoin="round"/>
    <line id="cross" y1="${top}" y2="${H - bottom}" stroke="var(--axis)" visibility="hidden"/></svg><div class="tip" hidden></div>`;
  const svg = $("svg", el), tip = $(".tip", el), cross = $("#cross", el);
  svg.addEventListener("pointermove", e => {
    const px = e.clientX - svg.getBoundingClientRect().left;
    const i = Math.max(0, Math.min(curve.length - 1, Math.round((px - left) / (W - left - right) * (curve.length - 1))));
    cross.setAttribute("x1", x(i)); cross.setAttribute("x2", x(i)); cross.setAttribute("visibility", "visible");
    tip.innerHTML = `${day(curve[i][0])}<br>Copying ${signed(curve[i][1])}<br>SPY ${signed(curve[i][2])}`;
    tip.hidden = false;
    tip.style.top = "44px";
    tip.style.left = `${x(i) > W / 2 ? x(i) - tip.offsetWidth : x(i) + 30}px`;
  });
  svg.addEventListener("pointerleave", () => { tip.hidden = true; cross.setAttribute("visibility", "hidden"); });
}

// ---- disclosures and settings -----------------------------------------------------------
async function disclosures() {
  view.innerHTML = `<form class="row" id="filter" role="search"><label>Ticker<input type="search" id="ticker" placeholder="NVDA" autocomplete="off"></label><button>Filter</button></form><div id="list"></div>`;
  const load = async () => {
    const q = "ticker=" + encodeURIComponent($("#ticker").value.trim());
    tradeList($("#list"), await api("trades?" + q), q, true);
  };
  $("#filter").addEventListener("submit", e => { e.preventDefault(); load(); });
  await load();
}

async function settings() {
  const s = state.settings, phone = await api("phone");
  const num = (k, label, min) => `<label>${label}<input type="number" name="${k}" value="${s[k]}" min="${min}" step="any" required></label>`;
  view.innerHTML = `<form id="settings">
    <fieldset><legend>Limits on every order</legend><p class="hint">A buy that would break a limit is reduced to fit, or left waiting for you.</p>
      <div class="row">${num("max_order", "Largest order ($)", 1)}${num("max_position", "Most in one ticker ($)", 1)}${num("max_daily", "Most spent per day ($)", 0)}${num("max_age_days", "Ignore buys older than (days)", 1)}</div></fieldset>
    <fieldset><legend>Loading disclosures</legend>
      <div class="row">${num("sync_hours", "Check every (hours)", 1)}${num("history_days", "History to load (days)", 30)}</div>
      <label class="check"><input type="checkbox" name="scan_all" ${s.scan_all ? "checked" : ""}>Load every member of Congress, to rank all of them</label>
      <p class="hint">Loading everyone takes about an hour the first time. Without it, only traders you follow are loaded.</p></fieldset>
    <button class="primary">Save settings</button></form>
    <h2>Open on your phone</h2>${phone.link ? `<p class="hint">Connect the phone to the same Wi-Fi as this computer, then scan this code with its camera. It signs the phone in, so anyone who scans it can place orders here.</p>
      <img class="qr" src="phone.svg" alt="QR code that opens Copy trader on your phone">
      <p class="hint">Or open this link on the phone: <a href="${esc(phone.link)}">${esc(phone.link)}</a></p>`
    : phone.on ? `<p class="hint">Phone access is on, but this computer isn't connected to a network.</p>`
    : `<p class="hint">Off. To turn it on, stop the app and start it with <code>python -m app --phone</code>. A QR code to scan will appear here.</p>`}`;
  $("#settings").addEventListener("submit", e => {
    e.preventDefault();
    const d = new FormData(e.target), body = { scan_all: d.has("scan_all") ? 1 : 0 };
    for (const [k, v] of d) if (k !== "scan_all") body[k] = Number(v);
    act(e.submitter, () => api("settings", body), "Settings saved");
  });
}

// ---- routing -----------------------------------------------------------------------------
async function render() {
  const [name, id] = (location.hash.slice(1) || "portfolio").split("/");
  for (const a of document.querySelectorAll("nav a")) {
    if (a.hash === `#${name === "trader" ? "traders" : name}`) a.setAttribute("aria-current", "page"); else a.removeAttribute("aria-current");
  }
  if (!state) return;
  try {
    await ({ traders, trades: disclosures, settings, trader: () => trader(Number(id)) }[name] || portfolio)();
  } catch (e) { view.innerHTML = empty(esc(e.message)); }
}

document.addEventListener("click", e => {
  const b = e.target.closest("button");
  if (!b) return;
  const d = b.dataset;
  if (d.person) location.hash = "trader/" + d.person;
  else if (d.approve) {
    const s = state.signals.find(x => x.id === Number(d.approve));
    if (state.broker.live && !confirm(`Place a REAL order: ${s.side} ${s.ticker}, copied from ${s.person}?`)) return;
    act(b, () => api(`signals/${d.approve}/approve`, {}), o => ({ filled: `${o.side === "buy" ? "Bought" : "Sold"} ${qty(o.filled_qty)} ${o.ticker} at ${usd(o.filled_price)}`, failed: `Order failed: ${o.error}` }[o.status] || "Order sent, waiting for the broker"));
  }
  else if (d.skip) act(b, () => api(`signals/${d.skip}/skip`, {}));
  else if (d.queue) act(b, () => api(`trades/${d.queue}/queue`, {}), "Added to Portfolio, waiting for you to place it");
  else if (b.id === "sync-now") act(b, () => api("sync", {}), "Checking for new filings");
  else if (b.id === "pause") act(b, () => api("settings", { paused: state.settings.paused ? 0 : 1 }));
});
window.addEventListener("hashchange", () => { window.scrollTo(0, 0); render(); });

(async () => {
  await refresh();
  await render();
  setInterval(async () => {
    const before = JSON.stringify([state?.signals, state?.orders, state?.positions]);
    await refresh();
    const onPortfolio = ["", "#portfolio"].includes(location.hash);
    if (onPortfolio && before !== JSON.stringify([state?.signals, state?.orders, state?.positions])) render();
  }, 5000);
})();
