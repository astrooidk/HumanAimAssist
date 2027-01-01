/* Grief UI preview — a browser recreation of the smoky glass overlay interface.
   All data is local to this page: the preview demonstrates the layout, the
   component states and the motion of the desktop app. */
(function () {
  'use strict';

  var $ = function (sel, root) { return (root || document).querySelector(sel); };
  var $$ = function (sel, root) { return Array.prototype.slice.call((root || document).querySelectorAll(sel)); };
  var icon = function (name, size) {
    return '<svg class="ic" width="' + (size || 16) + '" height="' + (size || 16) + '" aria-hidden="true"><use href="#i-' + name + '"/></svg>';
  };
  var esc = function (value) {
    return String(value).replace(/[&<>"']/g, function (c) {
      return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
    });
  };

  // ------------------------------------------------------------------ data

  var PAGES = [
    { id: 'assist', icon: 'target', label: 'Aimbot', title: 'Aimbot', desc: 'Live status for model-backed screen detection and hold-gated cursor assistance.' },
    { id: 'assist-settings', icon: 'sliders', label: 'Settings', title: 'Settings', desc: 'Capture region, target selection, cursor response and overlay.' },
    { id: 'assist-profiles', icon: 'layers', label: 'Profiles', title: 'Profiles', desc: 'Named presets for capture, targeting and overlay settings.' },
    { id: 'diagnostics', icon: 'info', label: 'Diagnostics', title: 'Diagnostics', desc: 'Check settings, profiles, scoring and CPU inference.' }
  ];

  var KEYS = ['Right mouse', 'Left mouse', 'Middle mouse', 'Mouse 4', 'Mouse 5', 'F1', 'F2', 'F3', 'F4', 'F5', 'F6', 'F7', 'F8', 'F9', 'F10', 'F11', 'F12', 'Space', 'Shift', 'Ctrl', 'Alt', 'Escape'];
  var COLOURS = [['#45c3ff', 'Sky blue'], ['#b58aff', 'Violet'], ['#65e6b4', 'Mint'], ['#f2f6ff', 'White'], ['#ffbd69', 'Amber']];
  var COLOUR_NAMES = COLOURS.map(function (c) { return c[1]; }).concat('Custom colour');

  var DET_DEFAULTS = {
    region_width: 320, region_height: 320, region_offset_x: 0, region_offset_y: 0,
    capture_fps: 60, render_fps: 60, confidence_percent: 20, aim_radius: 0,
    lock_target: true, include_training_targets: false, prefer_head_point: true,
    auto_switch_profiles: false, mouse_backend: 0,
    calibration_enabled: false, counts_per_pixel: 0,
    sensitivity: 35, smoothing: 85, body_point_offset: 10, prediction_ms: 0,
    fov_degrees: 30, mouse_dpi: 800, game_sensitivity: 1.0,
    activation_key: 0, pause_key: 7,
    show_overlay: true, show_capture_border: false, show_boxes: true, show_labels: true,
    show_confidence: true, show_target_line: true, show_prediction_line: false,
    show_aim_radius: true, show_crosshair: true,
    crosshair_size: 15, crosshair_width: 2, crosshair_period: 4, crosshair_colour: 0
  };

  var DIAG_LINES = [
    'Grief diagnostics', 'Build: C++20 native preview', 'External game capture: not used', 'Global mouse input / injection: not used', '',
    'PASS  Settings file found', 'PASS  Settings loaded and range-checked', 'PASS  Profile folder can be written',
    'PASS  Local target generation', 'PASS  Target selection and click-scoring pipeline', '', 'Model-backed detection',
    'PASS  ONNX model file found', 'PASS  CPU ONNX inference completed', '', 'All available local diagnostics passed.'
  ];

  var BACKGROUND_CANDIDATES = [
    'web/background.gif', 'web/background.webp', 'web/background.jpg', 'web/background.jpeg', 'web/background.png',
    'background.gif', 'background.webp', 'background.jpg', 'background.jpeg', 'background.png'
  ];

  var FONTS = ['Gothic Valentine', 'Poppins', 'Rajdhani', 'Bebas Neue', 'Orbitron', 'Space Grotesk', 'Playfair Display', 'Cinzel', 'Creepster', 'Pacifico', 'JetBrains Mono', 'Russo One'];
  var FONT_STORAGE = 'grief.font';

  var state = {
    page: 'assist',
    search: '',
    closed: false,
    bg: { blur: 0, brightness: 100, dim: 0, zoom: 100 },
    bgName: '',
    ui: { font: 'Gothic Valentine' },
    det: Object.assign({}, DET_DEFAULTS),
    dirty: { assist: false },
    assist: { phase: 'stopped', fps: 0, inf: 0, ms: 0, det: 0, held: false, aiming: false, moves: 0, backend: '', calibrating: false, calProgress: 0, calResult: 0, calMessage: '' },
    lastPrediction: 120,
    profiles: ['Default', 'Long range'],
    selected: 'Default',
    names: { assist: 'Default' },
    games: {},
    gameInput: '',
    activity: [],
    unread: 0,
    statusLine: { text: 'Detection is stopped', tone: 0 },
    notificationsOpen: false,
    dialog: null,
    popup: null,
    diagnostics: null
  };

  // ------------------------------------------------------------------ state helpers

  function getPath(path) {
    return path.split('.').reduce(function (acc, key) { return acc == null ? acc : acc[key]; }, state);
  }
  function setPath(path, value) {
    var keys = path.split('.');
    var obj = state;
    for (var i = 0; i < keys.length - 1; i++) {
      obj = obj[keys[i]];
      if (obj == null || typeof obj !== 'object') return;
    }
    obj[keys[keys.length - 1]] = value;
  }
  function kindOf() { return 'assist'; }
  function toneHex(tone) {
    return tone === 1 ? '#6be3ae' : tone === 2 ? '#f5c168' : tone === 3 ? '#ff7a90' : '#b44bff';
  }
  function statusInfo() {
    var a = state.assist;
    if (a.phase === 'running' && a.calibrating) return { text: 'Calibrating', color: '#b44bff', tone: 0, pulse: false };
    if (a.phase === 'loading') return { text: 'Loading model', color: '#f5c168', tone: 2, pulse: false };
    if (a.phase === 'running') return { text: 'Running', color: '#6be3ae', tone: 1, pulse: true };
    if (a.phase === 'paused') return { text: 'Paused', color: '#f5c168', tone: 2, pulse: false };
    return { text: 'Stopped', color: '#8e8e9c', tone: 0, pulse: false };
  }
  function relTime(at) {
    var s = Math.max(0, (Date.now() - at) / 1000);
    if (s < 3) return 'just now';
    if (s < 60) return Math.floor(s) + 's ago';
    if (s < 3600) return Math.floor(s / 60) + 'm ago';
    return Math.floor(s / 3600) + 'h ago';
  }

  var TRANSFORMS = {
    aimHeight: {
      read: function (raw) { return Math.min(1, Math.max(0, 1 - Number(raw) / 100)); },
      write: function (v) { return (1 - v) * 100; }
    }
  };

  var COMBO = {
    'det.activation_key': { items: KEYS, suffix: ' - hold' },
    'det.pause_key': { items: KEYS, suffix: ' - pause' },
    'det.mouse_backend': { items: ['Auto (Teensy first)', 'Windows mouse_event', 'Windows SendInput'] },
    'det.crosshair_colour': { items: COLOUR_NAMES },
    'ui.font': { items: FONTS }
  };

  // ------------------------------------------------------------------ backdrop

  var BG_STORAGE = 'grief.background';
  var BG_IMAGE_STORAGE = 'grief.backgroundImage';

  function backgroundLabel() {
    return state.bgName || 'Built-in backdrop';
  }

  function applyBackground() {
    var root = document.documentElement;
    root.style.setProperty('--bg-blur', Number(state.bg.blur || 0).toFixed(1) + 'px');
    root.style.setProperty('--bg-brightness', (Number(state.bg.brightness || 100) / 100).toFixed(2));
    root.style.setProperty('--bg-dim', (Number(state.bg.dim || 0) / 100).toFixed(2));
    root.style.setProperty('--bg-zoom', (Number(state.bg.zoom || 100) / 100).toFixed(3));
  }

  function persistBackground() {
    try {
      localStorage.setItem(BG_STORAGE, JSON.stringify(state.bg));
    } catch (err) { /* storage may be unavailable */ }
  }

  function setBackgroundImage(src, name, persist) {
    var image = $('#backdropImage');
    var backdrop = $('#backdrop');
    if (!image || !backdrop) return;
    if (src) {
      image.style.backgroundImage = 'url("' + src + '")';
      backdrop.classList.add('has-image');
      state.bgName = name || 'Custom image';
      if (persist) {
        try { localStorage.setItem(BG_IMAGE_STORAGE, src); }
        catch (err) { toast('This image is too large to remember after a reload; it stays for this session.', 2); }
      }
    } else {
      image.style.backgroundImage = '';
      backdrop.classList.remove('has-image');
      state.bgName = '';
      if (persist) {
        try { localStorage.removeItem(BG_IMAGE_STORAGE); } catch (err) { /* ignore */ }
      }
    }
    var label = $('#bgName');
    if (label) label.textContent = backgroundLabel();
  }

  function loadBackdrop() {
    var stored = null;
    try { stored = localStorage.getItem(BG_IMAGE_STORAGE); } catch (err) { stored = null; }
    if (stored) {
      setBackgroundImage(stored, 'Custom image', false);
      return;
    }
    var index = 0;
    function next() {
      if (index >= BACKGROUND_CANDIDATES.length) {
        setBackgroundImage('', '', false);
        return;
      }
      var src = BACKGROUND_CANDIDATES[index++];
      var img = new Image();
      img.onload = function () { setBackgroundImage(src, src.split('/').pop(), false); };
      img.onerror = next;
      img.src = src;
    }
    next();
  }

  function restoreBackgroundSettings() {
    try {
      var raw = localStorage.getItem(BG_STORAGE);
      if (raw) {
        var saved = JSON.parse(raw);
        if (saved && typeof saved === 'object') {
          ['blur', 'brightness', 'dim', 'zoom'].forEach(function (key) {
            if (typeof saved[key] === 'number' && isFinite(saved[key])) state.bg[key] = saved[key];
          });
        }
      }
    } catch (err) { /* ignore */ }
    applyBackground();
  }

  function applyFont() {
    var family = state.ui.font && FONTS.indexOf(state.ui.font) >= 0 ? state.ui.font : FONTS[0];
    document.documentElement.style.setProperty('--font', '"' + family + '", "Poppins", "Segoe UI", system-ui, sans-serif');
  }

  function persistFont() {
    try { localStorage.setItem(FONT_STORAGE, state.ui.font); } catch (err) { /* ignore */ }
  }

  function restoreFont() {
    try {
      var saved = localStorage.getItem(FONT_STORAGE);
      if (saved && FONTS.indexOf(saved) >= 0) state.ui.font = saved;
    } catch (err) { /* ignore */ }
    applyFont();
  }

  // ------------------------------------------------------------------ notifications

  function refreshStatus() {
    var info = statusInfo();
    var a = state.assist;

    var dot = $('#statusDot');
    if (dot) {
      dot.style.setProperty('--dot', info.color);
      dot.classList.toggle('pulsing', info.pulse);
    }
    var statusText = $('#statusText');
    if (statusText) statusText.textContent = info.text;
    var statusLine = $('#statusLine');
    if (statusLine) {
      statusLine.title = state.statusLine.text;
      statusLine.classList.toggle('error', state.statusLine.tone === 3);
    }

    $$('[data-action="assist-pause"]').forEach(function (btn) {
      btn.disabled = a.phase !== 'running' && a.phase !== 'paused';
      var paused = a.phase === 'paused';
      var label = btn.querySelector('span');
      if (label) label.textContent = paused ? 'Resume' : 'Pause';
      var use = btn.querySelector('use');
      if (use) use.setAttribute('href', paused ? '#i-play' : '#i-pause');
    });
    $$('[data-action="assist-stop"]').forEach(function (btn) { btn.disabled = a.phase === 'stopped'; });
    $$('[data-toggle="assist_enabled"]').forEach(function (row) {
      var box = $('.check', row);
      if (box) box.setAttribute('aria-checked', String(a.phase !== 'stopped'));
      row.classList.toggle('disabled', a.phase === 'loading');
    });

    $$('.cat').forEach(function (tab) {
      if (tab.dataset.nav === state.page) tab.setAttribute('aria-current', 'page');
      else tab.removeAttribute('aria-current');
    });

    var bellDot = $('#bellDot');
    if (bellDot) bellDot.hidden = state.unread <= 0 || state.notificationsOpen;
    var bellBtn = $('#bellBtn');
    if (bellBtn) bellBtn.setAttribute('aria-expanded', state.notificationsOpen ? 'true' : 'false');
  }

  function toast(text, tone) {
    var host = $('#toasts');
    var node = document.createElement('div');
    node.className = 'toast';
    node.style.setProperty('--tone', toneHex(tone));
    var name = tone === 1 ? 'check' : tone === 2 ? 'timer' : tone === 3 ? 'close' : 'spark';
    node.innerHTML = icon(name, 15) + '<span>' + esc(text) + '</span>';
    host.appendChild(node);
    while (host.children.length > 4) host.removeChild(host.firstChild);
    var life = tone === 3 ? 5200 : 3400;
    setTimeout(function () {
      node.classList.add('out');
      setTimeout(function () { if (node.parentNode) node.parentNode.removeChild(node); }, 240);
    }, life);
  }

  function report(text, tone) {
    tone = tone || 0;
    state.statusLine = { text: text, tone: tone };
    state.activity.unshift({ text: text, tone: tone, at: Date.now() });
    if (state.activity.length > 40) state.activity.pop();
    state.unread = Math.min(99, state.unread + 1);
    refreshStatus();
    toast(text, tone);
    if (state.notificationsOpen) renderLayer();
  }

  function renderLayer() {
    var layer = $('#layer');
    var html = '';
    if (state.notificationsOpen) {
      var rows = state.activity.length
        ? state.activity.slice(0, 8).map(function (entry) {
            return '<div class="panel-row" style="--tone:' + toneHex(entry.tone) + '"><i></i><div><b>' + esc(entry.text) + '</b><time>' + relTime(entry.at) + '</time></div></div>';
          }).join('')
        : '<div class="empty">' + icon('bell', 26) + '<b>Nothing has happened yet</b><span>Saved settings, profile changes and detection events appear here.</span></div>';
      html += '<div class="panel-scrim" data-action="close-panel"></div>' +
        '<div class="panel" role="dialog" aria-label="Activity"><div class="panel-head"><h3>Activity</h3>' +
        '<button class="btn small" type="button" data-action="clear-activity"' + (state.activity.length ? '' : ' disabled') + '>Clear</button></div>' +
        '<div class="panel-list">' + rows + '</div></div>';
    }
    if (state.dialog) {
      var d = state.dialog;
      html += '<div class="scrim" data-action="dialog-cancel"></div>' +
        '<div class="dialog' + (d.danger ? ' danger' : '') + '" role="alertdialog" aria-modal="true">' +
        '<div class="dialog-head"><div class="dialog-icon">' + icon(d.danger ? 'trash' : 'refresh', 17) + '</div><h2>' + esc(d.title) + '</h2></div>' +
        '<p>' + esc(d.message) + '</p>' +
        '<div class="dialog-actions"><button class="btn" type="button" data-action="dialog-cancel">Cancel</button>' +
        '<button class="btn ' + (d.danger ? 'danger' : 'primary') + '" type="button" data-action="dialog-accept">' + esc(d.confirmLabel) + '</button></div></div>';
    }
    layer.innerHTML = html;
  }
  function openDialog(options) {
    state.dialog = options;
    state.notificationsOpen = false;
    renderLayer();
    refreshStatus();
  }
  function closeDialog() { state.dialog = null; renderLayer(); }
  function closePanel() {
    if (!state.notificationsOpen) return;
    state.notificationsOpen = false;
    renderLayer();
    refreshStatus();
  }
  function togglePanel() {
    state.notificationsOpen = !state.notificationsOpen;
    if (state.notificationsOpen) { state.unread = 0; state.dialog = null; }
    renderLayer();
    refreshStatus();
  }

  // ------------------------------------------------------------------ popups / combos

  function comboText(path) {
    var cfg = COMBO[path];
    var idx = Number(getPath(path));
    var label = cfg.items[idx] || cfg.items[0];
    return cfg.suffix ? label + cfg.suffix : label;
  }

  function closePopup() {
    if (!state.popup) return;
    state.popup.anchor.setAttribute('aria-expanded', 'false');
    if (state.popup.el.parentNode) state.popup.el.parentNode.removeChild(state.popup.el);
    state.popup = null;
  }

  function updateComboButton(btn, path) {
    var span = btn.querySelector('span');
    if (span) span.textContent = comboText(path);
  }

  function patchSwatches() {
    $$('[data-swatch]').forEach(function (sw) {
      var path = sw.dataset.swatch;
      var idx = Number(getPath(path));
      sw.style.background = idx < COLOURS.length ? COLOURS[idx][0] : 'conic-gradient(#b44bff, #6be3ae, #f5c168, #ff7a90, #b44bff)';
    });
  }

  function chooseCombo(btn, path, idx) {
    closePopup();
    if (path.indexOf('colour') >= 0 && idx >= COLOURS.length) {
      setPath(path, COLOURS.length);
      updateComboButton(btn, path);
      patchSwatches();
      onSettingChanged(kindOf(path));
      toast('The desktop app opens the system colour dialog for a custom colour.', 0);
      return;
    }
    setPath(path, idx);
    updateComboButton(btn, path);
    if (path.indexOf('colour') >= 0) patchSwatches();
    if (path === 'ui.font') {
      applyFont();
      persistFont();
      return;
    }
    onSettingChanged(kindOf(path));
  }

  function openCombo(btn) {
    var path = btn.dataset.combo;
    var cfg = COMBO[path];
    if (!cfg) return;
    if (state.popup && state.popup.anchor === btn) { closePopup(); return; }
    closePopup();
    var cur = Number(getPath(path));
    var pop = document.createElement('div');
    pop.className = 'popup';
    pop.setAttribute('role', 'listbox');
    pop.innerHTML = cfg.items.map(function (label, i) {
      return '<button type="button" role="option" aria-selected="' + (i === cur) + '" data-i="' + i + '">' + esc(label) + (i === cur ? icon('check', 12) : '') + '</button>';
    }).join('');
    document.body.appendChild(pop);
    var r = btn.getBoundingClientRect();
    var pw = pop.offsetWidth;
    var ph = pop.offsetHeight;
    var left = Math.min(Math.max(6, r.left), window.innerWidth - pw - 6);
    var top = r.bottom + 6;
    if (top + ph > window.innerHeight - 8) top = Math.max(8, r.top - ph - 6);
    pop.style.left = left + 'px';
    pop.style.top = top + 'px';
    $$('button', pop).forEach(function (item) {
      item.addEventListener('click', function (e) {
        e.stopPropagation();
        chooseCombo(btn, path, Number(item.dataset.i));
      });
    });
    btn.setAttribute('aria-expanded', 'true');
    state.popup = { anchor: btn, el: pop };
  }

  document.addEventListener('pointerdown', function (e) {
    if (state.popup && !state.popup.el.contains(e.target) && !state.popup.anchor.contains(e.target)) closePopup();
  });

  // ------------------------------------------------------------------ component html

  function fmtVal(spec, value) {
    if (spec.zero && Number(value) === 0) return spec.zero;
    var text = spec.dec ? Number(value).toFixed(spec.dec) : String(Math.round(Number(value)));
    return text + (spec.unit || '');
  }

  function spec(bind, label, min, max, extra) {
    return Object.assign({ bind: bind, label: label, min: min, max: max, step: 1, unit: '', dec: 0, zero: '' }, extra || {});
  }

  function sliderHtml(s) {
    var raw = Number(getPath(s.bind));
    var value = s.transform ? TRANSFORMS[s.transform].read(raw) : raw;
    var f = (value - s.min) / Math.max(1e-9, s.max - s.min);
    return '<div class="srow" data-srow="' + s.bind + '">' +
      '<div class="srow-top"><span class="lbl">' + esc(s.label) + '</span><span class="valbox" data-val="' + s.bind + '">' + esc(fmtVal(s, value)) + '</span></div>' +
      '<div class="slider" role="slider" tabindex="0" aria-label="' + esc(s.label) + '" aria-valuemin="' + s.min + '" aria-valuemax="' + s.max + '" aria-valuenow="' + value + '"' +
      ' data-bind="' + s.bind + '" data-min="' + s.min + '" data-max="' + s.max + '" data-step="' + s.step + '" data-unit="' + esc(s.unit) + '" data-dec="' + s.dec + '" data-zero="' + esc(s.zero) + '"' +
      (s.transform ? ' data-transform="' + s.transform + '"' : '') +
      ' style="--f:' + Math.min(1, Math.max(0, f)).toFixed(4) + '"><div class="track"></div><div class="fill"></div><div class="thumb"></div></div></div>';
  }

  function toggleState(path) {
    if (path === 'assist_enabled') return state.assist.phase !== 'stopped';
    if (path === 'prediction_enabled') return Number(state.det.prediction_ms) > 0;
    return !!getPath(path);
  }

  function checkRow(bind, label) {
    var checked = toggleState(bind);
    return '<div class="crow" data-toggle="' + bind + '" role="button" tabindex="0">' +
      '<span class="lbl">' + esc(label) + '</span>' +
      '<button class="check" type="button" role="checkbox" aria-checked="' + (checked ? 'true' : 'false') + '" aria-label="' + esc(label) + '" tabindex="-1">' + icon('check', 14) + '</button></div>';
  }

  function pickRow(bind, label, valueText, swatch) {
    return '<div class="row"><span class="lbl">' + esc(label) + (swatch || '') + '</span>' +
      '<button class="pick" type="button" aria-haspopup="listbox" aria-expanded="false" data-combo="' + bind + '"><span>' + esc(valueText) + '</span>' + icon('chevron-down', 13) + '</button></div>';
  }

  function colourRow(bind, label) {
    var idx = Number(getPath(bind));
    var hex = idx < COLOURS.length ? COLOURS[idx][0] : '#b44bff';
    return pickRow(bind, label, COLOUR_NAMES[idx] || COLOUR_NAMES[0], '<i class="swatch" data-swatch="' + bind + '" style="background:' + hex + '"></i>');
  }

  function telemetryRow(label, id, value, cls) {
    return '<div class="row"><span class="lbl">' + esc(label) + '</span><b class="vbox ' + (cls || 'idle') + '" id="' + id + '">' + esc(value) + '</b></div>';
  }

  function card(iconName, title, hint, body, options) {
    options = options || {};
    var head = '<div class="card-head">' + icon(iconName, 16) + '<h2>' + esc(title) + '</h2>' +
      (hint ? '<span class="hint" title="' + esc(hint) + '">(?)</span>' : '') +
      (options.actions ? '<div class="card-actions">' + options.actions + '</div>' : '') + '</div>';
    return '<section class="card' + (options.full ? ' full' : '') + '">' + head +
      (body ? '<div class="card-body">' + body + '</div>' : '') + '</section>';
  }

  function stickyFooter(saveLabel) {
    var dirty = state.dirty.assist;
    return '<div class="savebar" data-sticky="assist">' +
      '<span class="save-state' + (dirty ? ' dirty' : '') + '"><i class="dot" style="--dot:' + (dirty ? 'var(--amber)' : 'var(--mint)') + '"></i>' + (dirty ? 'Unsaved changes' : 'No unsaved changes') + '</span>' +
      '<div class="save-actions"><button class="btn" type="button" data-action="defaults-assist">Restore defaults</button>' +
      '<button class="btn primary" type="button" data-action="save-assist">' + esc(saveLabel) + '</button></div></div>';
  }

  function refreshSticky() {
    var bar = $('.savebar[data-sticky="assist"]');
    if (!bar) return;
    var dirty = state.dirty.assist;
    var stateEl = $('.save-state', bar);
    if (!stateEl) return;
    stateEl.classList.toggle('dirty', dirty);
    stateEl.innerHTML = '<i class="dot" style="--dot:' + (dirty ? 'var(--amber)' : 'var(--mint)') + '"></i>' + (dirty ? 'Unsaved changes' : 'No unsaved changes');
  }

  // ------------------------------------------------------------------ live stats

  var teleShown = { fps: 0, inf: 0, ms: 0, det: 0, moves: 0, fail: 0 };
  var teleIdle = true;
  var teleRaf = 0;
  var teleLast = 0;

  function setTeleText(id, text, idle) {
    var el = document.getElementById(id);
    if (!el) return;
    if (el.textContent !== text) el.textContent = text;
    el.classList.toggle('idle', idle);
  }

  function tweenStep(ts) {
    teleRaf = requestAnimationFrame(tweenStep);
    if (teleIdle) { teleLast = 0; return; }
    var dt = teleLast ? Math.min(0.05, (ts - teleLast) / 1000) : 0.016;
    teleLast = ts;
    var a = state.assist;
    var k = 1 - Math.exp(-dt * 9.5);
    teleShown.fps += (a.fps - teleShown.fps) * k;
    teleShown.inf += (a.inf - teleShown.inf) * k;
    teleShown.ms += (a.ms - teleShown.ms) * k;
    teleShown.det += (a.det - teleShown.det) * k;
    teleShown.moves += (a.moves - teleShown.moves) * k;
    teleShown.fail += (0 - teleShown.fail) * k;
    setTeleText('tCap', String(Math.round(teleShown.fps)), false);
    setTeleText('tInf', String(Math.round(teleShown.inf)), false);
    setTeleText('tLat', teleShown.ms.toFixed(1), false);
    setTeleText('tDet', String(Math.round(teleShown.det)), false);
    setTeleText('tMoves', String(Math.round(teleShown.moves)), false);
    setTeleText('tFail', String(Math.round(teleShown.fail)), false);
  }

  function ensureTweenLoop() {
    if (!teleRaf) teleRaf = requestAnimationFrame(tweenStep);
  }

  function patchTelemetry() {
    var a = state.assist;
    var idle = a.phase === 'stopped' || a.phase === 'loading';
    var info = statusInfo();
    teleIdle = idle;
    if (idle) {
      ['tCap', 'tInf', 'tLat', 'tDet', 'tMoves', 'tFail'].forEach(function (id) { setTeleText(id, '\u2014', true); });
      teleShown = { fps: 0, inf: 0, ms: 0, det: 0, moves: 0, fail: 0 };
    } else {
      teleShown.fps = Math.min(teleShown.fps, a.fps + 20);
      ensureTweenLoop();
    }
    var move = $('#heroMovement');
    if (move) {
      move.textContent = a.aiming ? 'Tracking the target' : a.held ? 'Key held, no target' : 'Idle';
      move.classList.toggle('good', !!a.aiming);
      move.classList.toggle('idle', !a.aiming);
    }
    var stateBox = $('#tState');
    if (stateBox) {
      stateBox.textContent = info.text;
      stateBox.classList.toggle('idle', a.phase === 'stopped');
      stateBox.classList.toggle('good', a.phase === 'running');
    }
    refreshStatus();
  }

  // ------------------------------------------------------------------ bindings

  function onSettingChanged() {
    if (!state.dirty.assist) {
      state.dirty.assist = true;
      state.statusLine = { text: 'Unsaved assist settings', tone: 2 };
    }
    refreshSticky();
    refreshStatus();
  }

  function updateSliderNode(node, value, display) {
    var min = Number(node.dataset.min);
    var max = Number(node.dataset.max);
    var f = (value - min) / Math.max(1e-9, max - min);
    node.style.setProperty('--f', Math.min(1, Math.max(0, f)).toFixed(4));
    node.setAttribute('aria-valuenow', String(value));
    node.setAttribute('aria-valuetext', fmtVal(display, value));
  }

  function syncSlider(node, value) {
    if (!node) return;
    var display = { unit: node.dataset.unit || '', dec: Number(node.dataset.dec) || 0, zero: node.dataset.zero || '' };
    updateSliderNode(node, value, display);
    var valEl = document.querySelector('[data-val="' + node.dataset.bind + '"]');
    if (valEl) valEl.textContent = fmtVal(display, value);
  }

  function bindSliders(root) {
    $$('.slider', root).forEach(function (node) {
      var bind = node.dataset.bind;
      var min = Number(node.dataset.min);
      var max = Number(node.dataset.max);
      var step = Number(node.dataset.step) || 1;
      var transform = node.dataset.transform ? TRANSFORMS[node.dataset.transform] : null;
      var display = { unit: node.dataset.unit || '', dec: Number(node.dataset.dec) || 0, zero: node.dataset.zero || '' };
      function currentDisplay() {
        var raw = Number(getPath(bind));
        return transform ? transform.read(raw) : raw;
      }
      function apply(rawValue) {
        var v = Math.min(max, Math.max(min, rawValue));
        v = min + Math.round((v - min) / step) * step;
        v = Math.min(max, Math.max(min, Number(v.toFixed(6))));
        var stored = transform ? Number(transform.write(v).toFixed(4)) : v;
        setPath(bind, stored);
        if (bind === 'det.prediction_ms' && v > 0) state.lastPrediction = v;
        updateSliderNode(node, v, display);
        var valEl = root.querySelector('[data-val="' + bind + '"]');
        if (valEl) {
          valEl.textContent = fmtVal(display, v);
          valEl.classList.remove('bump');
          void valEl.offsetWidth;
          valEl.classList.add('bump');
        }
        if (bind.indexOf('bg.') === 0) {
          applyBackground();
          persistBackground();
          return;
        }
        onSettingChanged();
      }
      function fromClientX(clientX) {
        var r = node.getBoundingClientRect();
        var left = r.left + 7;
        var right = r.right - 7;
        var f = Math.min(1, Math.max(0, (clientX - left) / Math.max(1, right - left)));
        return min + f * (max - min);
      }
      node.addEventListener('pointerdown', function (e) {
        e.preventDefault();
        if (node.setPointerCapture) { try { node.setPointerCapture(e.pointerId); } catch (err) { /* ignore */ } }
        node.classList.add('dragging');
        apply(fromClientX(e.clientX));
      });
      node.addEventListener('pointermove', function (e) {
        if (node.classList.contains('dragging')) apply(fromClientX(e.clientX));
      });
      function release() { node.classList.remove('dragging'); }
      node.addEventListener('pointerup', release);
      node.addEventListener('pointercancel', release);
      node.addEventListener('keydown', function (e) {
        var cur = currentDisplay();
        var next = null;
        if (e.key === 'ArrowLeft' || e.key === 'ArrowDown') next = cur - step;
        else if (e.key === 'ArrowRight' || e.key === 'ArrowUp') next = cur + step;
        else if (e.key === 'PageDown') next = cur - step * 10;
        else if (e.key === 'PageUp') next = cur + step * 10;
        else if (e.key === 'Home') next = min;
        else if (e.key === 'End') next = max;
        if (next !== null) { e.preventDefault(); apply(next); }
      });
    });
  }

  function applyToggle(path, next) {
    if (path === 'assist_enabled') {
      if (next) startAssist(); else stopAssist();
      return;
    }
    if (path === 'prediction_enabled') {
      if (next) {
        state.det.prediction_ms = state.lastPrediction > 0 ? state.lastPrediction : 120;
      } else {
        if (state.det.prediction_ms > 0) state.lastPrediction = state.det.prediction_ms;
        state.det.prediction_ms = 0;
      }
      syncSlider(document.querySelector('.slider[data-bind="det.prediction_ms"]'), state.det.prediction_ms);
      onSettingChanged();
      return;
    }
    setPath(path, next);
    onSettingChanged();
  }

  function bindToggles(root) {
    $$('.crow', root).forEach(function (row) {
      function activate() {
        if (row.classList.contains('disabled')) return;
        var path = row.dataset.toggle;
        var next = !toggleState(path);
        var box = $('.check', row);
        if (box) {
          box.setAttribute('aria-checked', String(next));
          box.classList.remove('pop');
          void box.offsetWidth;
          box.classList.add('pop');
        }
        applyToggle(path, next);
      }
      row.addEventListener('click', activate);
      row.addEventListener('keydown', function (e) {
        if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); activate(); }
      });
    });
  }

  function bindCombos(root) {
    $$('.pick', root).forEach(function (btn) {
      btn.addEventListener('click', function (e) { e.stopPropagation(); openCombo(btn); });
    });
  }

  function bindTextInputs(root) {
    $$('[data-text]', root).forEach(function (input) {
      input.addEventListener('input', function () { setPath(input.dataset.text, input.value); });
    });
  }

  function bindBackgroundFile(root) {
    var bgFile = $('#bgFile', root);
    if (!bgFile) return;
    bgFile.addEventListener('change', function () {
      var file = bgFile.files && bgFile.files[0];
      if (!file) return;
      var reader = new FileReader();
      reader.onload = function () {
        setBackgroundImage(String(reader.result), file.name, true);
        toast('Background changed to ' + file.name, 1);
      };
      reader.onerror = function () { toast('That image could not be read', 3); };
      reader.readAsDataURL(file);
    });
  }

  function bindPage(root) {
    bindSliders(root);
    bindToggles(root);
    bindCombos(root);
    bindTextInputs(root);
    bindBackgroundFile(root);
  }

  // ------------------------------------------------------------------ navigation

  var navPos = null;

  function placeNavIndicator(animate) {
    var nav = $('#cats');
    var ind = nav && $('.cat-indicator', nav);
    if (!ind) return;
    var active = $('.cat[aria-current="page"]', nav);
    if (!active) { ind.style.opacity = '0'; return; }
    var target = { x: active.offsetLeft, y: active.offsetTop, w: active.offsetWidth, h: active.offsetHeight };
    var from = animate ? navPos : null;
    if (from && (from.x !== target.x || from.y !== target.y || from.w !== target.w || from.h !== target.h)) {
      ind.classList.add('no-anim');
      ind.style.width = from.w + 'px';
      ind.style.height = from.h + 'px';
      ind.style.transform = 'translate3d(' + from.x + 'px,' + from.y + 'px,0)';
      ind.style.opacity = '1';
      void ind.offsetWidth;
      ind.classList.remove('no-anim');
    } else if (!from && navPos === null) {
      ind.classList.add('no-anim');
    }
    ind.style.width = target.w + 'px';
    ind.style.height = target.h + 'px';
    ind.style.transform = 'translate3d(' + target.x + 'px,' + target.y + 'px,0)';
    ind.style.opacity = '1';
    navPos = target;
    if (ind.classList.contains('no-anim')) {
      requestAnimationFrame(function () { ind.classList.remove('no-anim'); });
    }
  }

  function renderNav() {
    var nav = $('#cats');
    if (!nav) return;
    var q = state.search.trim().toLowerCase();
    var items = PAGES.filter(function (p) { return !q || p.label.toLowerCase().indexOf(q) >= 0; });
    if (!items.length) {
      nav.innerHTML = '<span class="cat-indicator" aria-hidden="true"></span><div class="cats-empty">No pages match that search.</div>';
      placeNavIndicator(false);
      return;
    }
    nav.innerHTML = '<span class="cat-indicator" aria-hidden="true"></span>' + items.map(function (p) {
      return '<button class="cat" type="button" data-nav="' + p.id + '"' + (p.id === state.page ? ' aria-current="page"' : '') + '>' +
        icon(p.icon, 17) + '<span>' + esc(p.label) + '</span></button>';
    }).join('');
    placeNavIndicator(true);
  }

  function closeLayers() {
    closePanel();
    closePopup();
    if (state.dialog) closeDialog();
  }

  function go(id) {
    if (!PAGES.some(function (p) { return p.id === id; })) return;
    state.page = id;
    state.search = '';
    var search = $('#search');
    if (search) search.value = '';
    closeLayers();
    renderAll(true);
  }

  function rerenderPage() { renderPage(); }

  function renderPage() {
    var meta = PAGES.filter(function (p) { return p.id === state.page; })[0];
    var host = $('#page');
    host.innerHTML = BUILDERS[state.page](meta);
    bindPage(host);
    patchSwatches();
    patchTelemetry();
  }

  function renderAll(animate) {
    var meta = PAGES.filter(function (p) { return p.id === state.page; })[0];
    renderNav();
    var crumb = $('#crumbPage');
    if (crumb) crumb.textContent = meta.title;
    var title = $('#pageTitle');
    if (title) title.textContent = meta.title;
    var headMeta = $('#headMeta');
    if (headMeta) headMeta.textContent = 'Target: closest';
    renderPage();
    var scroll = $('#pageScroll');
    if (scroll) scroll.scrollTop = 0;
    refreshSticky();
    refreshStatus();
  }

  function refreshViews() {
    if (state.page === 'assist') rerenderPage();
    else { refreshStatus(); patchTelemetry(); }
  }

  function setClosed(closed) {
    state.closed = closed;
    document.body.classList.toggle('closed', closed);
    var veil = $('#closedVeil');
    if (veil) veil.hidden = !closed;
    if (closed) closeLayers();
    else refreshStatus();
  }

  // ------------------------------------------------------------------ pages

  function buildAssist() {
    var a = state.assist;
    var idle = a.phase === 'stopped' || a.phase === 'loading';
    var dash = '\u2014';
    var left = '';
    left += card('gear', 'General', 'Start and stop detection, and set the core aim height and confidence.',
      checkRow('assist_enabled', 'Enabled') +
      sliderHtml(spec('det.body_point_offset', 'Aim height', 0, 1, { step: 0.01, dec: 2, transform: 'aimHeight' })) +
      sliderHtml(spec('det.confidence_percent', 'Model confidence', 1, 99, { unit: '%' })) +
      '<div class="actions-row">' +
      '<button class="btn" type="button" data-action="assist-pause"' + (a.phase === 'running' || a.phase === 'paused' ? '' : ' disabled') + '>' +
      icon(a.phase === 'paused' ? 'play' : 'pause', 13) + '<span>' + (a.phase === 'paused' ? 'Resume' : 'Pause') + '</span></button>' +
      '<button class="btn" type="button" data-action="assist-stop"' + (a.phase === 'stopped' ? ' disabled' : '') + '>' + icon('stop', 13) + '<span>Stop</span></button></div>');

    left += card('keyboard', 'Activation', 'Hold the activation key to move the cursor onto the closest detected target; the pause key interrupts at once.',
      pickRow('det.activation_key', 'Key 1', comboText('det.activation_key')) +
      pickRow('det.pause_key', 'Key 2', comboText('det.pause_key')) +
      pickRow('det.mouse_backend', 'Mouse output', comboText('det.mouse_backend')));

    left += card('timer', 'Prediction', 'Lead the cursor ahead of a moving target using its tracked velocity.',
      checkRow('prediction_enabled', 'Enabled') +
      sliderHtml(spec('det.prediction_ms', 'Prediction', 0, 500, { unit: ' ms' })));

    left += card('gauge', 'Telemetry', 'Live values while assistance runs.',
      '<div class="row"><span class="lbl">Status</span><b class="vbox' + (a.phase === 'running' ? ' good' : ' idle') + '" id="tState">' + esc(statusInfo().text) + '</b></div>' +
      telemetryRow('Capture FPS', 'tCap', idle ? dash : Math.round(a.fps), idle ? 'idle' : '') +
      telemetryRow('Inference FPS', 'tInf', idle ? dash : Math.round(a.inf), idle ? 'idle' : '') +
      telemetryRow('Latency ms', 'tLat', idle ? dash : a.ms.toFixed(1), idle ? 'idle' : '') +
      telemetryRow('Detections', 'tDet', idle ? dash : a.det, idle ? 'idle' : '') +
      telemetryRow('Moves sent', 'tMoves', idle ? dash : a.moves, idle ? 'idle' : '') +
      telemetryRow('Failed input', 'tFail', idle ? dash : 0, idle ? 'idle' : '') +
      '<div class="row"><span class="lbl">Cursor movement</span><b class="vbox' + (a.aiming ? ' good' : ' idle') + '" id="heroMovement">' + esc(a.aiming ? 'Tracking the target' : a.held ? 'Key held, no target' : 'Idle') + '</b></div>' +
      '<p class="note">Cursor movement only happens while the activation key is held. Releasing the key, pressing pause or choosing Stop stops movement at once. DirectX capture sees fullscreen games; use the Teensy mouse bridge or run as administrator if a game ignores synthetic input. No automatic clicks, no hidden input methods, no anti-cheat bypass.</p>');

    var right = '';
    right += card('scope', 'FOV / Aim range', 'The capture range and what the visible overlay draws.',
      sliderHtml(spec('det.fov_degrees', 'Capture field of view', 5, 170, { unit: ' deg' })) +
      sliderHtml(spec('det.aim_radius', 'Aim radius', 0, 1200, { unit: ' px', zero: 'Off' })) +
      checkRow('det.show_aim_radius', 'Show aim radius') +
      checkRow('det.show_capture_border', 'Show capture border') +
      sliderHtml(spec('det.crosshair_width', 'Line thickness', 1, 8, { unit: ' px' })));

    right += card('crosshair', 'Accuracy', 'How quickly and smoothly the cursor closes the gap to the target.',
      sliderHtml(spec('det.smoothing', 'Smoothness', 5, 95, { unit: '%' })) +
      sliderHtml(spec('det.sensitivity', 'Lock-on strength', 1, 200, { unit: '%' })) +
      sliderHtml(spec('det.mouse_dpi', 'Mouse DPI', 100, 3200, { step: 50, unit: ' dpi' })) +
      sliderHtml(spec('det.game_sensitivity', 'In-game sensitivity', 0.1, 10, { step: 0.05, dec: 2, unit: 'x' })) +
      checkRow('det.calibration_enabled', 'Use measured gain') +
      '<div class="actions-row">' +
      '<button class="btn" type="button" data-action="calibrate"' + (a.phase === 'running' ? '' : ' disabled') + '>' + icon('pulse', 13) + '<span>' + (a.calibrating ? 'Cancel calibration' : 'Calibrate aim gain') + '</span></button></div>' +
      '<p class="note" id="calNote">' + esc(calibrationNoteText()) + '</p>');

    right += card('eye', 'Target selection', 'Which detection is chosen and held while the key is down.',
      checkRow('det.lock_target', 'Keep a stable tracked target') +
      checkRow('det.include_training_targets', 'Include training-target classes') +
      checkRow('det.prefer_head_point', 'Prefer a head point when present') +
      checkRow('det.auto_switch_profiles', 'Switch profile for the bound game in front') +
      '<p class="note">Holding the activation key locks the closest detected target and moves the mouse onto it; releasing it stops movement at once.</p>');

    return '<div class="col">' + left + '</div><div class="col">' + right + '</div>';
  }

  function buildAssistSettings() {
    var d = state.det;
    var a = state.assist;
    var left = '';
    left += card('monitor', 'Capture region', 'The screen area the detector reads.',
      sliderHtml(spec('det.region_width', 'Capture width', 160, 1920, { unit: ' px' })) +
      sliderHtml(spec('det.region_height', 'Capture height', 160, 1080, { unit: ' px' })) +
      sliderHtml(spec('det.region_offset_x', 'Horizontal offset', -960, 960, { unit: ' px' })) +
      sliderHtml(spec('det.region_offset_y', 'Vertical offset', -540, 540, { unit: ' px' })) +
      sliderHtml(spec('det.capture_fps', 'Capture limit', 5, 240, { unit: ' fps' })) +
      sliderHtml(spec('det.render_fps', 'Overlay limit', 1, 240, { unit: ' fps' })));

    left += card('crosshair', 'Cursor response', 'Lock-on strength, smoothing and calibration.',
      sliderHtml(spec('det.sensitivity', 'Lock-on strength', 1, 200, { unit: '%' })) +
      sliderHtml(spec('det.smoothing', 'Smoothing', 5, 95, { unit: '%' })) +
      sliderHtml(spec('det.fov_degrees', 'Capture field of view', 5, 170, { unit: ' deg' })) +
      sliderHtml(spec('det.mouse_dpi', 'Mouse DPI', 100, 3200, { step: 50, unit: ' dpi' })) +
      sliderHtml(spec('det.game_sensitivity', 'In-game sensitivity', 0.1, 10, { step: 0.05, dec: 2, unit: 'x' })) +
      sliderHtml(spec('det.prediction_ms', 'Prediction', 0, 500, { unit: ' ms' })) +
      sliderHtml(spec('det.body_point_offset', 'Aim point from top of body', 0, 100, { unit: '%' })) +
      pickRow('det.mouse_backend', 'Mouse output', comboText('det.mouse_backend')) +
      '<div class="actions-row">' +
      '<button class="btn" type="button" data-action="calibrate"' + (a.phase === 'running' ? '' : ' disabled') + '>' + icon('pulse', 13) + '<span>' + (a.calibrating ? 'Cancel calibration' : 'Calibrate aim gain') + '</span></button></div>' +
      '<p class="note" id="calNote">' + esc(calibrationNoteText()) + '</p>' +
      checkRow('det.calibration_enabled', 'Use measured gain') +
      '<p class="note">Measured gain: ' + (Number(d.counts_per_pixel) > 0 ? esc(Number(d.counts_per_pixel).toFixed(3) + ' counts per pixel') : 'not calibrated yet') + '</p>');

    left += card('keyboard', 'Keys', 'Hold to assist, tap to pause.',
      pickRow('det.activation_key', 'Activation key', comboText('det.activation_key')) +
      pickRow('det.pause_key', 'Pause key', comboText('det.pause_key')));

    var right = '';
    right += card('info', 'Font', 'The typeface used across the whole interface.',
      pickRow('ui.font', 'Interface font', comboText('ui.font')) +
      '<p class="note">' + esc(FONTS.length + ' fonts are ready to use. The default is Gothic Valentine; the choice is saved on this device.') + '</p>');

    right += card('monitor', 'Background', 'The image behind the interface. Adjust its blur and tone; it stays on this device.',
      '<div class="row"><span class="lbl">Image</span>' +
      '<button class="pick" type="button" data-action="pick-background"><span id="bgName">' + esc(backgroundLabel()) + '</span>' + icon('folder', 13) + '</button></div>' +
      '<input type="file" id="bgFile" accept="image/png,image/jpeg,image/gif,image/webp,image/bmp" hidden>' +
      sliderHtml(spec('bg.blur', 'Blur', 0, 30, { unit: ' px' })) +
      sliderHtml(spec('bg.brightness', 'Brightness', 40, 140, { unit: '%' })) +
      sliderHtml(spec('bg.dim', 'Dim', 0, 80, { unit: '%' })) +
      sliderHtml(spec('bg.zoom', 'Zoom', 100, 160, { unit: '%' })) +
      '<div class="actions-row"><button class="btn" type="button" data-action="clear-background">Use built-in backdrop</button></div>' +
      '<p class="note">Choose a PNG, JPG, GIF or WebP from this device. The built-in backdrop is used until an image is chosen.</p>');

    right += card('target', 'Target selection', 'Which detection is chosen and held.',
      sliderHtml(spec('det.confidence_percent', 'Model confidence', 1, 99, { unit: '%' })) +
      sliderHtml(spec('det.aim_radius', 'Aim radius (0 = off)', 0, 1200, { unit: ' px', zero: 'Off' })) +
      checkRow('det.lock_target', 'Keep a stable tracked target') +
      checkRow('det.include_training_targets', 'Include training-target classes') +
      checkRow('det.prefer_head_point', 'Prefer a head point when present') +
      checkRow('det.auto_switch_profiles', 'Switch profile for the bound game in front'));

    right += card('eye', 'Overlay & crosshair', 'What the visible overlay draws.',
      checkRow('det.show_overlay', 'Show transparent overlay') +
      checkRow('det.show_capture_border', 'Capture-region border') +
      checkRow('det.show_boxes', 'Detection boxes (one rainbow outline each)') +
      checkRow('det.show_target_line', 'Selected-target line') +
      checkRow('det.show_prediction_line', 'Prediction line') +
      checkRow('det.show_aim_radius', 'Aim-radius ring') +
      checkRow('det.show_crosshair', 'Center crosshair') +
      '<div class="card-gap"></div>' +
      sliderHtml(spec('det.crosshair_size', 'Crosshair size', 3, 80, { unit: ' px' })) +
      sliderHtml(spec('det.crosshair_width', 'Crosshair width', 1, 8, { unit: ' px' })) +
      sliderHtml(spec('det.crosshair_period', 'Spin period', 0, 20, { step: 0.1, dec: 1, unit: ' s', zero: 'Still' })) +
      colourRow('det.crosshair_colour', 'Crosshair colour'));

    return '<div class="col">' + left + '</div><div class="col">' + right + '</div>' + stickyFooter('Save & apply');
  }

  function buildProfiles() {
    var list = state.profiles;
    var sel = state.selected;
    var name = state.names.assist;
    var rows = list.length
      ? list.map(function (n) {
          var binding = state.games[n] || '';
          return '<button class="prow" type="button" data-action="select-profile" data-name="' + esc(n) + '"' + (n === sel ? ' aria-current="true"' : '') + '>' +
            icon(n === sel ? 'layers' : 'folder', 15) + '<span>' + esc(n) + (binding ? '  \u00b7  ' + esc(binding) : '') + '</span></button>';
        }).join('')
      : '<div class="empty">' + icon('layers', 26) + '<b>No profiles yet</b><span>Name a configuration on the right and choose Save as to keep it here.</span></div>';

    var form = '<label class="field-label" for="profileName">Profile name</label>' +
      '<input class="field" id="profileName" type="text" data-text="names.assist" value="' + esc(name) + '" placeholder="Name this configuration" autocomplete="off" spellcheck="false">' +
      '<label class="field-label" for="profileGame">Bound game process</label>' +
      '<input class="field" id="profileGame" type="text" data-text="gameInput" value="' + esc(state.gameInput || '') + '" placeholder="e.g. cs2.exe" autocomplete="off" spellcheck="false">' +
      '<div class="form-actions">' +
      '<button class="btn" type="button" data-action="bind-profile"' + (sel ? '' : ' disabled') + '>Bind</button>' +
      '<button class="btn primary" type="button" data-action="save-profile">Save as</button>' +
      '<button class="btn" type="button" data-action="load-profile"' + (sel ? '' : ' disabled') + '>Load selected</button>' +
      '<button class="btn" type="button" data-action="rename-profile"' + (sel ? '' : ' disabled') + '>Rename selected</button>' +
      '<button class="btn danger span" type="button" data-action="delete-profile"' + (sel ? '' : ' disabled') + '>Delete selected</button>' +
      '</div>' +
      '<p class="note">A profile keeps capture region, target selection, cursor response, keys and overlay settings together. Enter a game process such as cs2.exe and choose Save as (or Bind) so auto-switch loads this profile when that game is in front. Loading asks before replacing unsaved edits.</p>';

    var left = card('layers', 'Saved profiles', list.length + ' stored', rows);
    var right = card('folder', 'Store or apply', 'assist_profiles', form);
    return '<div class="col">' + left + '</div><div class="col">' + right + '</div>';
  }

  function lineClass(line) {
    if (line.indexOf('PASS') === 0) return 'pass';
    if (line.indexOf('FAIL') === 0) return 'fail';
    if (line.indexOf('WARN') === 0) return 'warn';
    if (line.indexOf('INFO') === 0) return 'info';
    if (line.indexOf('Grief diagnostics') === 0 || line.indexOf('Model-backed') === 0) return 'head';
    return '';
  }

  function buildDiagnostics() {
    var has = !!state.diagnostics;
    var actions = '<button class="btn small" type="button" data-action="copy-report"' + (has ? '' : ' disabled') + '>' + icon('copy', 13) + '<span>Copy report</span></button>' +
      '<button class="btn small primary" type="button" data-action="run-diagnostics">' + icon('pulse', 13) + '<span>Run diagnostics</span></button>';
    var body = has
      ? '<div class="report">' + state.diagnostics.map(function (line) {
          if (!line) return '<div class="blank"></div>';
          return '<div class="' + lineClass(line) + '">' + esc(line) + '</div>';
        }).join('') + '</div>'
      : '<div class="empty">' + icon('pulse', 30) + '<b>No report yet</b>' +
        '<span>Checks settings, profile storage, target scoring and CPU inference on this machine.</span>' +
        '<button class="btn primary" type="button" data-action="run-diagnostics">' + icon('pulse', 13) + '<span>Run diagnostics</span></button></div>';
    return card('info', 'Diagnostic report', has ? 'also written to diagnostics.log' : 'not run yet', body, { actions: actions, full: true });
  }

  var BUILDERS = {
    'assist': buildAssist,
    'assist-settings': buildAssistSettings,
    'assist-profiles': buildProfiles,
    'diagnostics': buildDiagnostics
  };

  // ------------------------------------------------------------------ assist simulation

  var assistTimer = 0;
  var loadTimer = 0;
  var calTimer = 0;
  var assistTick = 0;

  function calibrationNoteText() {
    var a = state.assist;
    if (a.calibrating) return 'Measuring\u2026 ' + Math.round(a.calProgress) + '%';
    if (a.calResult > 0) return 'Measured ' + a.calResult.toFixed(3) + ' counts per pixel';
    if (a.calMessage) return a.calMessage;
    return a.phase === 'running' ? 'Hold activation on a visible target' : 'Start assistance to calibrate';
  }

  function patchCalNote() {
    var note = $('#calNote');
    if (note) note.textContent = calibrationNoteText();
    var label = $('[data-action="calibrate"] span');
    if (label) label.textContent = state.assist.calibrating ? 'Cancel calibration' : 'Calibrate aim gain';
  }

  function calibrateStep() {
    var a = state.assist;
    if (!a.calibrating) return;
    a.calProgress = Math.min(100, a.calProgress + 25);
    patchCalNote();
    refreshStatus();
    if (a.calProgress >= 100) {
      a.calibrating = false;
      a.calResult = 0.104;
      a.calMessage = 'Calibration complete';
      state.det.calibration_enabled = true;
      state.det.counts_per_pixel = a.calResult;
      onSettingChanged();
      report('Calibration complete: 0.104 counts per pixel. Save to keep it.', 1);
      rerenderPage();
      return;
    }
    calTimer = setTimeout(calibrateStep, 520);
  }

  function toggleCalibration() {
    var a = state.assist;
    if (a.phase !== 'running') {
      report('Start assistance before calibrating aim gain', 2);
      return;
    }
    if (a.calibrating) {
      a.calibrating = false;
      clearTimeout(calTimer);
      a.calMessage = 'Calibration cancelled';
      report('Calibration cancelled', 0);
      patchCalNote();
      refreshStatus();
      return;
    }
    a.calibrating = true;
    a.calProgress = 0;
    a.calMessage = 'Hold the activation key on a visible target';
    report('Calibration started. Hold the activation key on a visible target.', 1);
    patchCalNote();
    refreshStatus();
    calTimer = setTimeout(calibrateStep, 520);
  }

  function startAssist() {
    if (state.assist.phase !== 'stopped') return;
    state.assist.phase = 'loading';
    state.assist.moves = 0;
    state.assist.calibrating = false;
    state.assist.calResult = 0;
    state.assist.calProgress = 0;
    state.assist.calMessage = '';
    refreshViews();
    clearTimeout(loadTimer);
    loadTimer = setTimeout(function () {
      if (state.assist.phase !== 'loading') return;
      state.assist.phase = 'running';
      state.assist.fps = 60;
      state.assist.inf = 24;
      state.assist.ms = 21;
      state.assist.det = 2;
      refreshViews();
      report('Assistance started. Hold the activation key for cursor movement.', 1);
    }, 1400);
    clearInterval(assistTimer);
    assistTimer = setInterval(function () {
      var a = state.assist;
      if (a.phase !== 'running') return;
      assistTick++;
      a.fps = 58 + Math.random() * 3;
      a.inf = 22 + Math.random() * 5;
      a.ms = 18 + Math.random() * 6;
      a.det = Math.max(0, Math.min(4, Math.round(a.det + (Math.random() - 0.5) * 1.6)));
      a.held = assistTick % 9 > 2 && !a.calibrating;
      a.aiming = a.held && a.det > 0 && !a.calibrating;
      if (a.aiming) a.moves += 2 + Math.floor(Math.random() * 6);
      if (a.calibrating) patchCalNote();
      patchTelemetry();
    }, 320);
  }

  function stopAssist() {
    clearTimeout(loadTimer);
    clearTimeout(calTimer);
    if (state.assist.phase === 'stopped') return;
    state.assist.phase = 'stopped';
    state.assist.held = false;
    state.assist.aiming = false;
    state.assist.calibrating = false;
    state.assist.moves = 0;
    refreshViews();
    report('Assistance stopped', 0);
  }

  function pauseAssist() {
    var a = state.assist;
    if (a.phase === 'running') {
      a.phase = 'paused';
      a.aiming = false;
      a.calibrating = false;
      clearTimeout(calTimer);
      refreshViews();
      report('Assistance paused', 2);
    } else if (a.phase === 'paused') {
      a.phase = 'running';
      refreshViews();
      report('Assistance resumed', 1);
    }
  }

  // ------------------------------------------------------------------ settings + profiles actions

  function saveAssist() {
    state.dirty.assist = false;
    report('Assist settings saved and applied', 1);
    refreshSticky();
  }

  function askDefaults() {
    openDialog({
      title: 'Restore assist defaults?',
      message: 'Every assist setting returns to its built-in default. Current edits are replaced.',
      confirmLabel: 'Restore defaults',
      danger: state.dirty.assist,
      onConfirm: function () {
        state.det = Object.assign({}, DET_DEFAULTS);
        state.dirty.assist = true;
        report('Assist settings restored to defaults. Save to keep them.', 2);
        rerenderPage();
        refreshSticky();
      }
    });
  }

  function runDiagnostics() {
    state.diagnostics = DIAG_LINES.slice();
    report('Diagnostics complete. The report was saved beside the application.', 1);
    rerenderPage();
  }

  function copyReport() {
    if (!state.diagnostics) return;
    var text = state.diagnostics.join('\n') + '\n';
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).then(function () {
        report('Report copied to the clipboard', 1);
      }, function () {
        report('Clipboard access was refused by the browser', 2);
      });
    } else {
      report('Clipboard access is not available here', 2);
    }
  }

  function selectProfile(name) {
    state.selected = name;
    state.names.assist = name;
    state.gameInput = state.games[name] || '';
    rerenderPage();
  }

  function sanitizeProcess(value) {
    var text = String(value || '').trim();
    var slash = Math.max(text.lastIndexOf('/'), text.lastIndexOf('\\'));
    if (slash >= 0) text = text.slice(slash + 1);
    return text.replace(/['"]/g, '').replace(/\s+/g, ' ').trim().toLowerCase().slice(0, 64);
  }

  function validProfileName(name) {
    if (!name) { report('Enter a profile name first', 2); return false; }
    if (name.length > 40) { report('Profile names can be at most 40 characters', 2); return false; }
    return true;
  }

  function profileSave() {
    var name = String(state.names.assist || '').trim();
    if (!validProfileName(name)) return;
    if (state.profiles.indexOf(name) < 0) state.profiles.push(name);
    state.selected = name;
    state.names.assist = name;
    state.games[name] = sanitizeProcess(state.gameInput);
    report('Assist profile saved', 1);
    rerenderPage();
  }

  function profileBind() {
    var sel = state.selected;
    if (!sel) { report('Select an assist profile first', 2); return; }
    var process = sanitizeProcess(state.gameInput);
    state.gameInput = process;
    state.games[sel] = process;
    report(process ? '"' + sel + '" is now bound to ' + process : 'Game binding cleared for "' + sel + '"', 1);
    rerenderPage();
  }

  function profileLoad() {
    var sel = state.selected;
    if (!sel) { report('Select a profile first', 2); return; }
    var apply = function () {
      state.dirty.assist = false;
      report('Assist profile loaded', 1);
      refreshSticky();
    };
    if (state.dirty.assist) {
      openDialog({
        title: 'Discard unsaved changes?',
        message: 'Your edited assist settings have not been saved. Loading "' + sel + '" replaces them.',
        confirmLabel: 'Load profile',
        danger: true,
        onConfirm: apply
      });
    } else {
      apply();
    }
  }

  function profileRename() {
    var sel = state.selected;
    if (!sel) { report('Select a profile to rename', 2); return; }
    var name = String(state.names.assist || '').trim();
    if (!validProfileName(name)) return;
    if (name === sel) { report('Enter a different name to rename the profile', 2); return; }
    if (state.profiles.indexOf(name) >= 0) { report('A profile with that name already exists', 2); return; }
    var list = state.profiles;
    list[list.indexOf(sel)] = name;
    if (state.games[sel] !== undefined) {
      state.games[name] = state.games[sel];
      delete state.games[sel];
    }
    state.selected = name;
    state.names.assist = name;
    report('Assist profile renamed', 1);
    rerenderPage();
  }

  function profileDelete() {
    var sel = state.selected;
    if (!sel) return;
    openDialog({
      title: 'Delete profile?',
      message: '"' + sel + '" will be removed from the assist profiles folder. This cannot be undone.',
      confirmLabel: 'Delete profile',
      danger: true,
      onConfirm: function () {
        state.profiles = state.profiles.filter(function (n) { return n !== sel; });
        delete state.games[sel];
        if (state.selected === sel) { state.selected = null; state.names.assist = ''; }
        report('Assist profile deleted', 1);
        rerenderPage();
      }
    });
  }

  // ------------------------------------------------------------------ actions

  var ACTIONS = {
    'assist-start': function () { startAssist(); },
    'assist-pause': function () { pauseAssist(); },
    'assist-stop': function () { stopAssist(); },
    'calibrate': function () { toggleCalibration(); },
    'bind-profile': function () { profileBind(); },
    'save-assist': function () { saveAssist(); },
    'defaults-assist': function () { askDefaults(); },
    'run-diagnostics': function () { runDiagnostics(); },
    'copy-report': function () { copyReport(); },
    'select-profile': function (el) { selectProfile(el.dataset.name); },
    'save-profile': function () { profileSave(); },
    'load-profile': function () { profileLoad(); },
    'rename-profile': function () { profileRename(); },
    'delete-profile': function () { profileDelete(); },
    'clear-activity': function () {
      state.activity = [];
      state.unread = 0;
      renderLayer();
      refreshStatus();
    },
    'pick-background': function () {
      var input = $('#bgFile');
      if (input) {
        input.value = '';
        input.click();
      }
    },
    'clear-background': function () {
      setBackgroundImage('', '', true);
      loadBackdrop();
      toast('Using the built-in backdrop', 0);
    },
    'close-panel': function () { closePanel(); },
    'dialog-cancel': function () { closeDialog(); },
    'dialog-accept': function () {
      var dialog = state.dialog;
      state.dialog = null;
      renderLayer();
      if (dialog && dialog.onConfirm) dialog.onConfirm();
    }
  };

  document.addEventListener('click', function (e) {
    var target = e.target;
    if (!target || !target.closest) return;
    var actionEl = target.closest('[data-action]');
    if (actionEl) {
      var fn = ACTIONS[actionEl.dataset.action];
      if (fn) { fn(actionEl, e); return; }
    }
    var navEl = target.closest('[data-nav]');
    if (navEl) { go(navEl.dataset.nav); }
  });

  // ------------------------------------------------------------------ init

  function init() {
    restoreFont();
    restoreBackgroundSettings();
    renderAll(false);
    loadBackdrop();

    var search = $('#search');
    if (search) {
      search.addEventListener('input', function () {
        state.search = search.value;
        renderNav();
      });
      search.addEventListener('keydown', function (e) {
        if (e.key === 'Enter') {
          var q = state.search.trim().toLowerCase();
          var match = PAGES.filter(function (p) { return p.label.toLowerCase().indexOf(q) >= 0; })[0];
          if (match) go(match.id);
        } else if (e.key === 'Escape') {
          search.blur();
        }
      });
    }

    var bellBtn = $('#bellBtn');
    if (bellBtn) bellBtn.addEventListener('click', function (e) { e.stopPropagation(); togglePanel(); });
    var gearBtn = $('#gearBtn');
    if (gearBtn) gearBtn.addEventListener('click', function () { go('assist-settings'); });
    var statusLine = $('#statusLine');
    if (statusLine) statusLine.addEventListener('click', function () { go('assist'); });
    var closeBtn = $('#closeBtn');
    if (closeBtn) closeBtn.addEventListener('click', function () { setClosed(true); });
    var reopenBtn = $('#reopenBtn');
    if (reopenBtn) reopenBtn.addEventListener('click', function () { setClosed(false); });

    document.addEventListener('keydown', function (e) {
      if (e.key !== 'Escape') return;
      if (state.popup) { closePopup(); return; }
      if (state.dialog) { closeDialog(); return; }
      if (state.notificationsOpen) { closePanel(); return; }
      if (state.closed) { setClosed(false); return; }
    });

    window.addEventListener('resize', function () { placeNavIndicator(false); });
    refreshStatus();
    patchTelemetry();
    ensureTweenLoop();
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init);
  } else {
    init();
  }
})();
