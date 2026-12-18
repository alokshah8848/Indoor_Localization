// SecureEdge Rescue dashboard: floor map (Leaflet CRS.Simple, 1 unit = 1 m), alerts, risk.
const $ = (s) => document.querySelector(s);
let site, map, zoneLayers = {}, tagMarkers = {}, riskChart;
const riskSeries = {};   // ip -> [{t, score}]

async function init() {
  site = await (await fetch('/api/site')).json();
  const W = site.site.width_m, H = site.site.height_m;
  map = L.map('map', { crs: L.CRS.Simple, minZoom: 3, maxZoom: 7, attributionControl: false });
  const bounds = [[0, 0], [H, W]];
  if (site.site.floorplan_image) L.imageOverlay('/static/' + site.site.floorplan_image, bounds).addTo(map);
  map.fitBounds(bounds);
  for (const [id, z] of Object.entries(site.zones)) {
    const [x0, y0, x1, y1] = z.rect;
    zoneLayers[id] = L.rectangle([[y0, x0], [y1, x1]], {
      color: z.geofence ? '#d92d20' : '#98a2b3', weight: 1,
      fillOpacity: z.geofence ? 0.15 : 0.03, dashArray: z.geofence ? '4 4' : null,
    }).bindTooltip(z.name).addTo(map);
  }
  for (const [id, a] of Object.entries(site.anchors)) {
    L.circleMarker([a.y, a.x], { radius: 5, color: '#667085', fillOpacity: 1 }).bindTooltip(id).addTo(map);
  }
  riskChart = new Chart($('#riskChart'), {
    type: 'line', data: { datasets: [] },
    options: { animation: false, parsing: false, plugins: { legend: { display: true } },
      scales: { x: { type: 'linear', ticks: { maxTicksLimit: 5, callback: (v) => new Date(v).toLocaleTimeString() } },
                y: { min: 0, max: 100, title: { display: true, text: 'risk score' } } } },
  });
  const state = await (await fetch('/api/state')).json();
  Object.entries(state.tags).forEach(([t, p]) => moveTag({ tag: t, ...p }));
  Object.entries(state.presence).forEach(([z, p]) => setPresence({ zone: z, ...p }));
  Object.entries(state.devices).forEach(([id, d]) => setDevice({ id, ...d }));
  Object.entries(state.risk).forEach(([ip, r]) => setRisk({ ip, ...r }));
  (await (await fetch('/api/alerts?limit=30')).json()).reverse().forEach(addAlert);
  connect();
}

function moveTag(p) {
  const ll = [p.y, p.x];
  if (!tagMarkers[p.tag]) {
    tagMarkers[p.tag] = L.circleMarker(ll, { radius: 9, color: '#2563eb', fillOpacity: 0.8 })
      .bindTooltip(p.tag, { permanent: true, direction: 'right' }).addTo(map);
  }
  tagMarkers[p.tag].setLatLng(ll);
}

function setPresence(p) {
  const z = zoneLayers[p.zone]; if (!z || site.zones[p.zone].geofence) return;
  const on = p.state === 'moving' || p.state === 'static';
  z.setStyle({ fillColor: on ? '#dc6803' : '#98a2b3', fillOpacity: p.state === 'moving' ? 0.3 : on ? 0.15 : 0.03 });
}

function addAlert(a) {
  const li = document.createElement('li');
  li.className = a.level;
  li.innerHTML = `<b></b><span></span><br><small></small>`;
  li.querySelector('b').textContent = a.title;
  li.querySelector('span').textContent = a.detail || '';
  li.querySelector('small').textContent = `${a.category} · ${new Date(a.ts).toLocaleTimeString()}`;
  $('#alerts').prepend(li);
}

const riskLatest = {};   // ip -> latest {score, level, reasons}
const LEVEL_RANK = { normal: 0, suspicious: 1, high: 2 };
function setRisk(r) {
  const s = (riskSeries[r.ip] ||= []);
  s.push({ x: Date.now(), y: r.score }); if (s.length > 120) s.shift();
  riskLatest[r.ip] = r;
  riskChart.data.datasets = Object.entries(riskSeries).map(([ip, d]) => ({ label: ip, data: d, pointRadius: 0 }));
  riskChart.update();
  const rows = Object.entries(riskLatest).sort((a, b) => b[1].score - a[1].score);
  const worst = rows.length ? rows.reduce((w, [, x]) => LEVEL_RANK[x.level] > LEVEL_RANK[w] ? x.level : w, 'normal') : 'normal';
  const pill = $('#risk-pill'); pill.className = 'pill ' + worst; pill.textContent = 'Network: ' + worst;
  $('#risk-list').innerHTML = '';
  for (const [ip, x] of rows) {
    const li = document.createElement('li');
    li.className = x.level;
    li.textContent = `${ip}: ${x.score} (${x.level})${x.level === 'high' ? ' · auto-block' : ''}` +
      `${x.reasons.length ? ' · ' + x.reasons.join(', ') : ''}`;
    $('#risk-list').append(li);
  }
}

// ---- Simulation only: ground truth from tools/simulate.py, never sent by real hardware ----
const truthMarkers = {}, errStats = {};   // tag -> {sum, n, last}
function setTruth(t) {
  $('#sim-card').hidden = false;
  const seen = new Set();
  for (const p of t.people) {
    seen.add(p.id);
    const ll = [p.y, p.x];
    if (!truthMarkers[p.id]) {
      truthMarkers[p.id] = p.tag
        ? L.circleMarker(ll, { radius: 6, color: '#039855', weight: 2, fill: false, dashArray: '2 3' })
        : L.circleMarker(ll, { radius: 8, color: '#d92d20', fillColor: '#d92d20', fillOpacity: 0.5 })
            .bindTooltip('untagged person (sim)', { direction: 'left' });
      truthMarkers[p.id].addTo(map);
    }
    truthMarkers[p.id].setLatLng(ll);
    const est = p.tag && tagMarkers[p.tag];
    if (est) {
      const e = est.getLatLng(), err = Math.hypot(e.lng - p.x, e.lat - p.y);
      const st = (errStats[p.tag] ||= { sum: 0, n: 0, last: 0 });
      st.sum += err; st.n += 1; st.last = err;
    }
  }
  for (const id of Object.keys(truthMarkers)) {
    if (!seen.has(id)) { truthMarkers[id].remove(); delete truthMarkers[id]; }
  }
  const tb = $('#sim-err tbody'); tb.innerHTML = '';
  for (const [tag, st] of Object.entries(errStats)) {
    const row = tb.insertRow();
    row.insertCell().textContent = tag;
    row.insertCell().textContent = st.last.toFixed(2) + ' m';
    row.insertCell().textContent = (st.sum / st.n).toFixed(2) + ' m';
  }
}

function setDevice(d) {
  let row = document.getElementById('dev-' + d.id);
  if (!row) { row = $('#devices tbody').insertRow(); row.id = 'dev-' + d.id; row.insertCell(); row.insertCell(); row.insertCell(); }
  row.cells[0].textContent = d.id; row.cells[1].textContent = d.kind;
  row.cells[2].textContent = new Date().toLocaleTimeString();
}

function connect() {
  const ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/ws`);
  ws.onopen = () => { $('#conn').className = 'pill on'; $('#conn').textContent = 'live'; };
  ws.onclose = () => { $('#conn').className = 'pill off'; $('#conn').textContent = 'offline'; setTimeout(connect, 2000); };
  ws.onmessage = (e) => {
    const { type, data } = JSON.parse(e.data);
    ({ position: moveTag, presence: setPresence, alert: addAlert, risk: setRisk, device: setDevice, truth: setTruth }[type] || (() => {}))(data);
  };
}

init();
