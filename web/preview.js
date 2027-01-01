/* Jewware UI preview — a browser recreation of the redesigned native interface.
   All data is local to this page: the preview demonstrates the layout, the
   component states and the motion of the desktop app. */
(function () {
  'use strict';

  var $ = function (sel, root) { return (root || document).querySelector(sel); };
  var $$ = function (sel, root) { return Array.prototype.slice.call((root || document).querySelectorAll(sel)); };
  var icon = function (name, size) {
    return '<svg class="ic" width="' + (size || 18) + '" height="' + (size || 18) + '" aria-hidden="true"><use href="#i-' + name + '"/></svg>';
  };
  var esc = function (value) {
    return String(value).replace(/[&<>"']/g, function (c) {
      return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
    });
  };

  // ------------------------------------------------------------------ data

  var PAGES = [
    { id: 'assist', group: 'assistance', icon: 'assist', label: 'Assist', title: 'Assist', desc: 'Live status for model-backed screen detection and hold-gated cursor assistance.' },
    { id: 'assist-settings', group: 'assistance', icon: 'sliders', label: 'Assist settings', title: 'Assist settings', desc: 'Capture region, target selection, cursor response and overlay.' },
    { id: 'assist-profiles', group: 'assistance', icon: 'layers', label: 'Assist profiles', title: 'Assist profiles', desc: 'Named presets for capture, targeting and overlay settings.' },
    { id: 'diagnostics', group: 'system', icon: 'pulse', label: 'Diagnostics', title: 'Diagnostics', desc: 'Check settings, profiles, scoring and CPU inference.' }
  ];
  var GROUPS = { assistance: 'Assistance', system: 'System' };
  var GROUP_ORDER = ['assistance', 'system'];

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
  var PRAC_DEFAULTS = {
    target_radius: 22, target_speed: 150, target_count: 3, duration_seconds: 60,
    aim_radius: 180, fps_cap: 120, crosshair_size: 14, crosshair_width: 2, crosshair_spin: 4,
    crosshair_colour: 0, show_crosshair: true, show_aim_radius: true, show_labels: true, show_trails: false
  };
  var DIAG_LINES = [
    'Jewware diagnostics', 'Build: C++20 native preview', 'External game capture: not used', 'Global mouse input / injection: not used', '',
    'PASS  Settings file found', 'PASS  Settings loaded and range-checked', 'PASS  Profile folder can be written',
    'PASS  Local target generation', 'PASS  Target selection and click-scoring pipeline', '', 'Model-backed detection',
    'PASS  ONNX model file found', 'PASS  CPU ONNX inference completed', '', 'All available local diagnostics passed.'
  ];

  var state = {
    page: 'assist',
    search: '',
    navOpen: false,
    det: Object.assign({}, DET_DEFAULTS),
    prac: Object.assign({}, PRAC_DEFAULTS),
    dirty: { assist: false, practice: false },
    assist: { phase: 'stopped', fps: 0, inf: 0, ms: 0, det: 0, held: false, aiming: false, moves: 0, backend: '', calibrating: false, calProgress: 0, calResult: 0, calMessage: '' },
    session: { active: false, elapsed: 0, hits: 0, misses: 0, streak: 0, best: 0, targets: [], cursor: { x: 180, y: 140 } },
    profiles: { assist: ['Default', 'Long range'], practice: ['Warm-up', 'Precision'] },
    selected: { assist: 'Default', practice: 'Warm-up' },
    names: { assist: 'Default', practice: 'Warm-up' },
    games: { assist: {}, practice: {} },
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
  function kindOf(path) { return path.indexOf('det.') === 0 ? 'assist' : 'practice'; }
  function toneHex(tone) {
    return tone === 1 ? '#5FD3A2' : tone === 2 ? '#E9B45F' : tone === 3 ? '#F07184' : '#8F7BFF';
  }
  function statusInfo() {
    var phase = state.assist.phase;
    if (phase === 'running' && state.assist.calibrating) return { text: 'Calibrating', color: '#8F7BFF', headline: 'Calibrating aim gain', detail: state.assist.calMessage || 'Hold the activation key on a visible target.', pulse: false };
    if (phase === 'loading') return { text: 'Loading model', color: '#E9B45F', headline: 'Loading the model', detail: 'Preparing the ONNX session and the capture region.', pulse: false };
    if (phase === 'running') return { text: 'Running', color: '#5FD3A2', headline: 'Detection is running', detail: 'Hold the activation key to move the cursor. Releasing it or pressing the pause key interrupts immediately.', pulse: true };
    if (phase === 'paused') return { text: 'Paused', color: '#E9B45F', headline: 'Assistance is paused', detail: 'Detection is paused. Resume or stop to continue.', pulse: false };
    return { text: 'Stopped', color: '#7C8499', headline: 'Detection is stopped', detail: 'Nothing is captured and no cursor movement is possible until you start assistance.', pulse: false };
  }
  function currentGroup() {
    var meta = PAGES.filter(function (p) { return p.id === state.page; })[0];
    return meta ? meta.group : 'assistance';
  }
  function relTime(at) {
    var s = Math.max(0, (Date.now() - at) / 1000);
    if (s < 3) return 'just now';
    if (s < 60) return Math.floor(s) + 's ago';
    if (s < 3600) return Math.floor(s / 60) + 'm ago';
    return Math.floor(s / 3600) + 'h ago';
  }

  // ------------------------------------------------------------------ notifications

  function refreshStatus() {
    var info = statusInfo();
    var a = state.assist;
    var pill = $('#statusPill');
    pill.style.setProperty('--tone', info.color);
    $('#pillText').textContent = info.text;
    var pd = $('#pillDot');
    pd.style.setProperty('--dot', info.color);
    pd.classList.toggle('pulsing', info.pulse);

    var ld = $('#liveDot');
    ld.style.setProperty('--dot', info.color);
    ld.classList.toggle('pulsing', info.pulse);
    $('#liveState').textContent = info.text;
    $('#liveFps').textContent = a.phase === 'running' ? Math.round(a.fps) + ' fps' : '';
    var line = $('#liveLine');
    line.textContent = state.statusLine.text;
    line.classList.toggle('error', state.statusLine.tone === 3);

    var rd = $('#railDot');
    rd.style.setProperty('--dot', info.color);
    rd.classList.toggle('pulsing', info.pulse);
    $('#railStatus').title = 'Detection: ' + info.text;

    var group = currentGroup();
    $$('.rail-btn').forEach(function (btn) { btn.setAttribute('aria-current', btn.dataset.rail === group ? 'true' : 'false'); });
    $('#bellDot').hidden = state.unread <= 0 || state.notificationsOpen;
    $('#bellBtn').setAttribute('aria-expanded', state.notificationsOpen ? 'true' : 'false');
  }

  function toast(text, tone) {
    var host = $('#toasts');
    var node = document.createElement('div');
    node.className = 'toast';
    node.style.setProperty('--tone', toneHex(tone));
    var name = tone === 1 ? 'check' : tone === 2 ? 'bolt' : tone === 3 ? 'close' : 'spark';
    node.innerHTML = icon(name, 16) + '<span>' + esc(text) + '</span>';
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
    patchActivityLists();
  }

  function patchActivityLists() {
    var host = $('#dashActivity');
    if (host) host.innerHTML = activityListHtml();
    if (state.notificationsOpen) renderLayer();
    refreshStatus();
  }

  function activityListHtml() {
    if (!state.activity.length) {
      return '<p class="helper-p" style="margin:8px 0 0">Detection events, saved settings and profile changes will appear here.</p>';
    }
    return state.activity.slice(0, 6).map(function (entry) {
      return '<div class="act-row" style="--tone:' + toneHex(entry.tone) + '"><i></i><span>' + esc(entry.text) + '</span><time>' + relTime(entry.at) + '</time></div>';
    }).join('');
  }

  function renderLayer() {
    var layer = $('#layer');
    var html = '';
    if (state.notificationsOpen) {
      var rows = state.activity.length
        ? state.activity.slice(0, 6).map(function (entry) {
            return '<div class="panel-row" style="--tone:' + toneHex(entry.tone) + '"><i></i><div><b>' + esc(entry.text) + '</b><time>' + relTime(entry.at) + '</time></div></div>';
          }).join('')
        : '<div class="empty">' + icon('bell', 26) + '<b>Nothing has happened yet</b><span>Saved settings, profile changes and detection events appear here.</span></div>';
      html += '<div class="panel-scrim" data-action="close-panel"></div>' +
        '<div class="panel" role="dialog" aria-label="Activity"><div class="panel-head"><h3>Activity</h3>' +
        '<button class="btn ghost small" type="button" data-action="clear-activity"' + (state.activity.length ? '' : ' disabled') + '>Clear</button></div>' +
        '<div class="panel-list">' + rows + '</div></div>';
    }
    if (state.dialog) {
      var d = state.dialog;
      html += '<div class="scrim" data-action="dialog-cancel"></div>' +
        '<div class="dialog' + (d.danger ? ' danger' : '') + '" role="alertdialog" aria-modal="true">' +
        '<div class="dialog-head"><div class="dialog-icon">' + icon(d.danger ? 'trash' : 'refresh', 18) + '</div><h2>' + esc(d.title) + '</h2></div>' +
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

  var COMBO = {
    'det.activation_key': { items: KEYS },
    'det.pause_key': { items: KEYS },
    'det.mouse_backend': { items: ['Auto (Teensy first)', 'Windows mouse_event', 'Windows SendInput'] },
    'det.crosshair_colour': { items: COLOUR_NAMES },
    'prac.crosshair_colour': { items: COLOUR_NAMES }
  };

  function closePopup() {
    if (!state.popup) return;
    state.popup.anchor.setAttribute('aria-expanded', 'false');
    if (state.popup.el.parentNode) state.popup.el.parentNode.removeChild(state.popup.el);
    state.popup = null;
  }

  function updateComboButton(btn, path) {
    var cfg = COMBO[path];
    var idx = Number(getPath(path));
    var span = btn.querySelector('span');
    if (span) span.textContent = cfg.items[idx] || cfg.items[0];
  }

  function patchSwatches() {
    $$('[data-swatch]').forEach(function (sw) {
      var path = sw.dataset.swatch;
      var idx = Number(getPath(path));
      sw.style.background = idx < COLOURS.length ? COLOURS[idx][0] : 'conic-gradient(#8f7bff, #5fd3a2, #e9b45f, #f07184, #8f7bff)';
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
    var value = Number(getPath(s.bind));
    var f = (value - s.min) / Math.max(1e-9, s.max - s.min);
    return '<div class="srow">' +
      '<div class="srow-head"><span class="lbl">' + esc(s.label) + '</span><span class="val" data-val="' + s.bind + '">' + esc(fmtVal(s, value)) + '</span></div>' +
      '<div class="slider" role="slider" tabindex="0" aria-label="' + esc(s.label) + '" aria-valuemin="' + s.min + '" aria-valuemax="' + s.max + '" aria-valuenow="' + value + '"' +
      ' data-bind="' + s.bind + '" data-min="' + s.min + '" data-max="' + s.max + '" data-step="' + s.step + '" data-unit="' + esc(s.unit) + '" data-dec="' + s.dec + '" data-zero="' + esc(s.zero) + '"' +
      ' style="--f:' + f.toFixed(4) + '"><div class="track"></div><div class="fill"></div><div class="thumb"></div></div></div>';
  }

  function toggleHtml(bind, label, checked) {
    return '<div class="trow" data-toggle="' + bind + '"><span class="lbl">' + esc(label) + '</span>' +
      '<button class="switch" type="button" role="switch" aria-checked="' + (checked ? 'true' : 'false') + '" aria-label="' + esc(label) + '"><span class="knob"></span></button></div>';
  }

  function comboRowHtml(bind, label, items, idx) {
    return '<div class="drow"><span class="lbl">' + esc(label) + '</span>' +
      '<button class="combo" type="button" aria-haspopup="listbox" aria-expanded="false" data-combo="' + bind + '"><span>' + esc(items[idx] || items[0]) + '</span>' + icon('chevron-down', 14) + '</button></div>';
  }

  function colourRowHtml(bind, label, idx) {
    var hex = idx < COLOURS.length ? COLOURS[idx][0] : '#8f7bff';
    return '<div class="drow"><span class="lbl">' + esc(label) + '<i class="swatch" data-swatch="' + bind + '" style="background:' + hex + '"></i></span>' +
      '<button class="combo" type="button" aria-haspopup="listbox" aria-expanded="false" data-combo="' + bind + '"><span>' + esc(COLOUR_NAMES[idx] || COLOUR_NAMES[0]) + '</span>' + icon('chevron-down', 14) + '</button></div>';
  }

  function sectionHead(title, detail) {
    return '<div class="sec-head"><h3>' + esc(title) + '</h3>' + (detail ? '<span>' + esc(detail) + '</span>' : '') + '</div>';
  }

  function kv(label, value) {
    return '<div class="kv"><span>' + esc(label) + '</span><b>' + esc(value) + '</b></div>';
  }

  function pageHead(meta, actions) {
    return '<div class="page-head"><div><h1>' + esc(meta.title) + '</h1><p>' + esc(meta.desc) + '</p></div>' +
      (actions ? '<div class="page-actions">' + actions + '</div>' : '') + '</div>';
  }

  function grid2(html) { return '<div class="grid2">' + html + '</div>'; }
  function grid3(html) { return '<div class="grid3">' + html + '</div>'; }

  function stickyFooter(kind, saveLabel) {
    var dirty = state.dirty[kind];
    return '<div class="sticky" data-sticky="' + kind + '">' +
      '<span class="sticky-state' + (dirty ? ' dirty' : '') + '"><i class="dot" style="--dot:' + (dirty ? 'var(--amber)' : 'var(--mint)') + '"></i>' + (dirty ? 'Unsaved changes' : 'No unsaved changes') + '</span>' +
      '<div class="sticky-actions"><button class="btn" type="button" data-action="defaults-' + kind + '">Restore defaults</button>' +
      '<button class="btn primary" type="button" data-action="save-' + kind + '">' + esc(saveLabel) + '</button></div></div>';
  }

  function refreshSticky(kind) {
    var bar = $('.sticky[data-sticky="' + kind + '"]');
    if (!bar) return;
    var dirty = state.dirty[kind];
    var stateEl = $('.sticky-state', bar);
    stateEl.classList.toggle('dirty', dirty);
    var dot = $('.dot', stateEl);
    if (dot) dot.style.setProperty('--dot', dirty ? 'var(--amber)' : 'var(--mint)');
    stateEl.innerHTML = '<i class="dot" style="--dot:' + (dirty ? 'var(--amber)' : 'var(--mint)') + '"></i>' + (dirty ? 'Unsaved changes' : 'No unsaved changes');
  }
  function refreshStickyAll() { refreshSticky('assist'); refreshSticky('practice'); }

  // ------------------------------------------------------------------ live stats

  function sessionText() {
    var s = state.session;
    if (s.active) {
      var left = Math.max(0, Math.ceil(state.prac.duration_seconds - s.elapsed));
      return { title: 'Session in progress', detail: left + ' seconds remaining. Click the targets in the practice range.' };
    }
    if (s.hits + s.misses > 0) {
      return { title: 'Last session complete', detail: 'Start again when you are ready; every session counts from zero.' };
    }
    return { title: 'Ready when you are', detail: 'A session uses your normal mouse. Nothing runs in the background.' };
  }

  function liveStats() {
    var s = state.session;
    var shots = s.hits + s.misses;
    var text = sessionText();
    return {
      hits: String(s.hits),
      misses: String(s.misses),
      accuracy: (shots > 0 ? Math.round((s.hits / shots) * 100) : 0) + '%',
      best: String(s.best),
      timeleft: s.active ? Math.max(0, Math.ceil(state.prac.duration_seconds - s.elapsed)) + ' s' : '\u2014',
      sessTitle: text.title,
      sessDetail: text.detail
    };
  }

  function patchLive() {
    var values = liveStats();
    $$('[data-live]').forEach(function (el) {
      var key = el.dataset.live;
      if (values[key] !== undefined) el.textContent = values[key];
    });
    var bar = $('#sessBar');
    if (bar) {
      var s = state.session;
      var shots = s.hits + s.misses;
      var frac = s.active ? Math.min(1, s.elapsed / Math.max(1, state.prac.duration_seconds)) : (shots > 0 ? 1 : 0);
      bar.style.width = (frac * 100).toFixed(1) + '%';
    }
    patchPracticeEmpty();
  }

  function patchPracticeEmpty() {
    var empty = document.getElementById('practiceEmpty');
    if (!empty) return;
    var s = state.session;
    empty.style.display = (!s.active && s.targets.length === 0) ? '' : 'none';
  }

  function patchTelemetry() {
    var a = state.assist;
    var idle = a.phase === 'stopped' || a.phase === 'loading';
    var cap = $('#mCap');
    if (cap) {
      cap.textContent = idle ? '\u2014' : String(Math.round(a.fps));
      cap.classList.toggle('idle', idle);
      $('#mInf').textContent = idle ? '\u2014' : String(Math.round(a.inf));
      $('#mInf').classList.toggle('idle', idle);
      $('#mLat').textContent = idle ? '\u2014' : a.ms.toFixed(1);
      $('#mLat').classList.toggle('idle', idle);
      $('#mDet').textContent = idle ? '\u2014' : String(a.det);
      $('#mDet').classList.toggle('idle', idle);
    }
    var move = $('#heroMovement');
    if (move) {
      move.textContent = a.aiming ? 'Aiming' : a.held ? 'Key held, idle' : 'Idle';
      move.classList.toggle('good', !!a.aiming);
    }
    var movesEl = $('#heroMoves');
    if (movesEl) movesEl.textContent = idle ? '\u2014' : String(a.moves);
    refreshStatus();
  }

  // ------------------------------------------------------------------ bindings

  function onSettingChanged(kind) {
    if (kind === 'assist') {
      if (!state.dirty.assist) {
        state.dirty.assist = true;
        state.statusLine = { text: 'Unsaved assist settings', tone: 2 };
      }
    } else if (!state.dirty.practice) {
      state.dirty.practice = true;
      state.statusLine = { text: 'Unsaved practice settings', tone: 2 };
    }
    refreshSticky(kind);
    refreshStatus();
  }

  function updateSliderNode(node, v) {
    var min = Number(node.dataset.min);
    var max = Number(node.dataset.max);
    var f = (v - min) / Math.max(1e-9, max - min);
    node.style.setProperty('--f', Math.min(1, Math.max(0, f)).toFixed(4));
    node.setAttribute('aria-valuenow', String(v));
    node.setAttribute('aria-valuetext', fmtVal({ unit: node.dataset.unit, dec: Number(node.dataset.dec) || 0, zero: node.dataset.zero, }, v));
  }

  function bindSliders(root) {
    $$('.slider', root).forEach(function (node) {
      var path = node.dataset.bind;
      var min = Number(node.dataset.min);
      var max = Number(node.dataset.max);
      var step = Number(node.dataset.step) || 1;
      var display = { unit: node.dataset.unit || '', dec: Number(node.dataset.dec) || 0, zero: node.dataset.zero || '' };
      function apply(raw) {
        var v = Math.min(max, Math.max(min, raw));
        v = min + Math.round((v - min) / step) * step;
        v = Math.min(max, Math.max(min, Number(v.toFixed(6))));
        setPath(path, v);
        updateSliderNode(node, v);
        var valEl = root.querySelector('[data-val="' + path + '"]');
        if (valEl) valEl.textContent = fmtVal(display, v);
        onSettingChanged(kindOf(path));
      }
      function fromClientX(clientX) {
        var r = node.getBoundingClientRect();
        var left = r.left + 9;
        var right = r.right - 9;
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
        var cur = Number(getPath(path));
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

  function bindToggles(root) {
    $$('.trow', root).forEach(function (row) {
      row.addEventListener('click', function () {
        var sw = $('.switch', row);
        if (!sw) return;
        var next = sw.getAttribute('aria-checked') !== 'true';
        sw.setAttribute('aria-checked', String(next));
        var path = row.dataset.toggle;
        setPath(path, next);
        onSettingChanged(kindOf(path));
      });
    });
  }

  function bindCombos(root) {
    $$('.combo', root).forEach(function (btn) {
      btn.addEventListener('click', function (e) { e.stopPropagation(); openCombo(btn); });
    });
  }

  function bindTextInputs(root) {
    $$('[data-text]', root).forEach(function (input) {
      input.addEventListener('input', function () { setPath(input.dataset.text, input.value); });
    });
  }

  function bindPage(root) {
    bindSliders(root);
    bindToggles(root);
    bindCombos(root);
    bindTextInputs(root);
  }

  // ------------------------------------------------------------------ navigation

  function renderNav() {
    var nav = $('#nav');
    var q = state.search.trim().toLowerCase();
    var html = '';
    var matches = 0;
    GROUP_ORDER.forEach(function (group) {
      var items = PAGES.filter(function (p) {
        return p.group === group && (!q || p.label.toLowerCase().indexOf(q) >= 0);
      });
      if (!items.length) return;
      html += '<div class="nav-group">' + GROUPS[group] + '</div>';
      items.forEach(function (p) {
        html += '<button class="nav-item" type="button" data-nav="' + p.id + '"' + (p.id === state.page ? ' aria-current="page"' : '') + '>' + icon(p.icon, 18) + '<span>' + esc(p.label) + '</span></button>';
        matches++;
      });
    });
    if (!matches) html += '<div class="nav-empty">No pages match that search.</div>';
    nav.innerHTML = html;
  }

  function setNavOpen(open) {
    state.navOpen = open;
    $('#sidebar').classList.toggle('open', open);
    $('#navScrim').hidden = !open;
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
    setNavOpen(false);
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
    setupPracticeCanvas();
    patchLive();
  }

  function renderAll(animate) {
    var meta = PAGES.filter(function (p) { return p.id === state.page; })[0];
    renderNav();
    $('#crumbGroup').textContent = GROUPS[meta.group];
    $('#crumbPage').textContent = meta.title;
    renderPage();
    if (animate) {
      var page = $('#page');
      page.classList.remove('enter');
      void page.offsetWidth;
      page.classList.add('enter');
    }
    refreshStickyAll();
    refreshStatus();
  }

  function buildSettingsPage(meta, cards, kind, saveLabel) {
    return pageHead(meta, '') + '<div class="page-scroll stack">' + cards + '</div>' + stickyFooter(kind, saveLabel);
  }

  function toggleRows(list) {
    return list.map(function (item) { return toggleHtml(item[0], item[1], getPath(item[0])); }).join('');
  }

  // ------------------------------------------------------------------ slider specs

  var ASSIST_SLIDERS = {
    region_w: spec('det.region_width', 'Capture width', 160, 1920, { unit: ' px' }),
    region_h: spec('det.region_height', 'Capture height', 160, 1080, { unit: ' px' }),
    offset_x: spec('det.region_offset_x', 'Horizontal offset', -960, 960, { unit: ' px' }),
    offset_y: spec('det.region_offset_y', 'Vertical offset', -540, 540, { unit: ' px' }),
    capture_fps: spec('det.capture_fps', 'Capture limit', 5, 240, { unit: ' fps' }),
    render_fps: spec('det.render_fps', 'Overlay limit', 1, 240, { unit: ' fps' }),
    confidence: spec('det.confidence_percent', 'Model confidence', 1, 99, { unit: '%' }),
    aim_radius: spec('det.aim_radius', 'Aim radius (0 = off)', 0, 1200, { unit: ' px', zero: 'Off' }),
    sensitivity: spec('det.sensitivity', 'Lock-on strength', 1, 200, { unit: '%' }),
    smoothing: spec('det.smoothing', 'Smoothing', 5, 95, { unit: '%' }),
    body_offset: spec('det.body_point_offset', 'Aim point from top of body', 0, 100, { unit: '%' }),
    prediction: spec('det.prediction_ms', 'Prediction', 0, 500, { unit: ' ms' }),
    fov: spec('det.fov_degrees', 'Capture field of view', 5, 170, { unit: ' deg' }),
    dpi: spec('det.mouse_dpi', 'Mouse DPI', 100, 3200, { step: 50, unit: ' dpi' }),
    game_sens: spec('det.game_sensitivity', 'In-game sensitivity', 0.1, 10, { step: 0.05, dec: 2, unit: 'x' }),
    xhair_size: spec('det.crosshair_size', 'Crosshair size', 3, 80, { unit: ' px' }),
    xhair_width: spec('det.crosshair_width', 'Crosshair width', 1, 8, { unit: ' px' }),
    xhair_period: spec('det.crosshair_period', 'Spin period', 0, 20, { step: 0.1, dec: 1, unit: ' s', zero: 'Still' })
  };

  var PRAC_SLIDERS = {
    radius: spec('prac.target_radius', 'Target size', 8, 60, { unit: ' px' }),
    speed: spec('prac.target_speed', 'Target speed', 20, 700, { unit: ' px/s' }),
    count: spec('prac.target_count', 'Targets at once', 1, 12),
    duration: spec('prac.duration_seconds', 'Session length', 15, 300, { unit: ' s' }),
    fps_cap: spec('prac.fps_cap', 'Render cap', 0, 240, { unit: ' fps', zero: 'Uncapped' }),
    aim_radius: spec('prac.aim_radius', 'Aim-radius highlight', 0, 600, { unit: ' px', zero: 'Off' }),
    xhair_size: spec('prac.crosshair_size', 'Star size', 4, 50, { unit: ' px' }),
    xhair_width: spec('prac.crosshair_width', 'Line width', 1, 8, { unit: ' px' }),
    xhair_spin: spec('prac.crosshair_spin', 'Spin period', 0, 20, { unit: ' s', zero: 'Still' })
  };

  // ------------------------------------------------------------------ pages

  function buildAssist(meta) {
    var a = state.assist;
    var d = state.det;
    var info = statusInfo();
    var idle = a.phase === 'stopped' || a.phase === 'loading';
    var dash = idle ? '\u2014' : null;
    var metrics = [
      ['mCap', dash || String(Math.round(a.fps)), 'Capture FPS'],
      ['mInf', dash || String(Math.round(a.inf)), 'Inference FPS'],
      ['mLat', dash || a.ms.toFixed(1), 'Latency ms'],
      ['mDet', dash || String(a.det), 'Detections']
    ];
    var movement = a.aiming ? 'Aiming' : a.held ? 'Key held, idle' : 'Idle';
    var hero = '<section class="card raised hero">' +
      '<div class="hero-left">' +
      '<span class="pill" style="--tone:' + info.color + '"><span class="dot' + (info.pulse ? ' pulsing' : '') + '" style="--dot:' + info.color + '"></span>' + info.text + '</span>' +
      '<h2>' + esc(info.headline) + '</h2>' +
      '<p>' + esc(info.detail) + '</p>' +
      '</div>' +
      '<div class="hero-metrics">' +
      metrics.map(function (m) {
        return '<div class="metric"><b id="' + m[0] + '"' + (idle ? ' class="idle"' : '') + '>' + m[1] + '</b><span>' + m[2] + '</span></div>';
      }).join('') +
      '</div></section>';
    var actions = '<div class="row-actions">' +
      '<button class="btn primary lg" type="button" data-action="assist-start"' + (a.phase === 'stopped' ? '' : ' disabled') + '>' + icon('play', 15) + '<span>Start assistance</span></button>' +
      '<button class="btn lg" type="button" data-action="assist-pause"' + (a.phase === 'running' || a.phase === 'paused' ? '' : ' disabled') + '>' +
      icon(a.phase === 'paused' ? 'play' : 'pause', 15) + '<span>' + (a.phase === 'paused' ? 'Resume' : 'Pause') + '</span></button>' +
      '<button class="btn lg" type="button" data-action="assist-stop"' + (a.phase === 'stopped' ? ' disabled' : '') + '>' + icon('stop', 15) + '<span>Stop</span></button>' +
      '</div>';
    var backendNames = ['Teensy Raw HID', 'Windows mouse_event', 'Windows SendInput'];
    var backendLabel = idle ? '\u2014' : backendNames[Math.max(0, Math.min(2, Number(d.mouse_backend) || 0))];
    var activation = '<section class="card">' + sectionHead('Activation', 'hold-gated') + '<div class="card-body">' +
      kv('Activation key', KEYS[d.activation_key]) + kv('Pause key', KEYS[d.pause_key]) +
      kv('Mouse output', backendLabel) +
      '<div class="kv"><span>Cursor movement</span><b id="heroMovement"' + (a.aiming ? ' class="good"' : '') + '>' + movement + '</b></div>' +
      '<div class="kv"><span>Moves sent</span><b id="heroMoves">' + (idle ? '\u2014' : String(a.moves)) + '</b></div>' +
      '<p class="helper-p">Cursor movement is applied only while the activation key is held. Releasing it, pressing the pause key or choosing Stop interrupts immediately.</p>' +
      '</div></section>';
    var capture = '<section class="card">' + sectionHead('Capture & model', 'sunxds_0.8.0.onnx') + '<div class="card-body">' +
      kv('Region', d.region_width + ' x ' + d.region_height + ' px') +
      kv('Offset', d.region_offset_x + ', ' + d.region_offset_y) +
      kv('Confidence', d.confidence_percent + '%') +
      kv('Capture limit', d.capture_fps + ' fps') +
      kv('Overlay limit', d.render_fps + ' fps') +
      '</div></section>';
    var rules = ['Cursor movement only happens while the activation key is held.',
      'Releasing the key, pressing pause or choosing Stop stops movement at once.',
      'DirectX capture sees fullscreen games; use the Teensy mouse bridge or run as administrator if a game ignores synthetic input.',
      'No automatic clicks, no hidden input methods, no anti-cheat bypass.'];
    var behaviour = '<section class="card">' + sectionHead('How assistance behaves', 'visible and interruptible') + '<div class="card-body">' +
      rules.map(function (r) { return '<div class="shield-row">' + icon('shield', 15) + esc(r) + '</div>'; }).join('') +
      '</div></section>';
    return pageHead(meta, '') + '<div class="page-scroll stack">' + hero + actions +
      '<div class="grid2 cards-row">' + activation + capture + '</div>' + behaviour + '</div>';
  }

  function buildAssistSettings(meta) {
    var d = state.det;
    var cards = '';
    cards += '<section class="card">' + sectionHead('Capture region', 'the screen area the detector reads') + '<div class="card-body">' +
      grid2([ASSIST_SLIDERS.region_w, ASSIST_SLIDERS.region_h, ASSIST_SLIDERS.offset_x, ASSIST_SLIDERS.offset_y, ASSIST_SLIDERS.capture_fps, ASSIST_SLIDERS.render_fps].map(sliderHtml).join('')) +
      '</div></section>';
    cards += '<section class="card">' + sectionHead('Target selection', 'which detection is chosen and held') + '<div class="card-body">' +
      grid2(sliderHtml(ASSIST_SLIDERS.confidence) + sliderHtml(ASSIST_SLIDERS.aim_radius)) +
      toggleRows([['det.lock_target', 'Keep a stable tracked target'], ['det.include_training_targets', 'Include training-target classes'], ['det.prefer_head_point', 'Prefer a head point when present'], ['det.auto_switch_profiles', 'Switch profile for the bound game in front']]) +
      '</div></section>';
    var a = state.assist;
    var gainNote = a.calibrating
      ? (a.calMessage || 'Hold the activation key on a visible target.')
      : (a.calResult > 0 ? 'Measured ' + a.calResult.toFixed(3) + ' counts per pixel'
        : (a.phase === 'running' ? 'Hold activation on a visible target' : 'Start assistance to calibrate'));
    cards += '<section class="card">' + sectionHead('Cursor response', 'lock-on strength, smoothing and calibration') + '<div class="card-body">' +
      grid2([ASSIST_SLIDERS.sensitivity, ASSIST_SLIDERS.smoothing, ASSIST_SLIDERS.fov, ASSIST_SLIDERS.dpi,
        ASSIST_SLIDERS.game_sens, ASSIST_SLIDERS.prediction, ASSIST_SLIDERS.body_offset,
        comboRowHtml('det.mouse_backend', 'Mouse output', COMBO['det.mouse_backend'].items, d.mouse_backend)].join('')) +
      '<div class="row-actions" style="margin-top:14px">' +
      '<button class="btn" type="button" data-action="calibrate"' + (a.phase === 'running' ? '' : ' disabled') + '>' + icon('pulse', 15) + '<span>' + (a.calibrating ? 'Cancel calibration' : 'Calibrate aim gain') + '</span></button>' +
      '<span class="helper-p" id="calNote" style="margin:0">' + esc(gainNote) + '</span></div>' +
      toggleRows([['det.calibration_enabled', 'Use measured gain']]) +
      '<p class="helper-p">Measured gain: ' + (Number(d.counts_per_pixel) > 0 ? esc(Number(d.counts_per_pixel).toFixed(3) + ' counts per pixel') : 'not calibrated yet') + '</p>' +
      '</div></section>';
    cards += '<section class="card">' + sectionHead('Keys', 'hold to assist, tap to pause') + '<div class="card-body">' +
      comboRowHtml('det.activation_key', 'Activation key', KEYS, d.activation_key) +
      comboRowHtml('det.pause_key', 'Pause key', KEYS, d.pause_key) +
      '</div></section>';
    var flags = [
      ['det.show_overlay', 'Show transparent overlay'], ['det.show_capture_border', 'Capture-region border'],
      ['det.show_boxes', 'Detection boxes'], ['det.show_labels', 'Class labels'],
      ['det.show_confidence', 'Confidence values'], ['det.show_target_line', 'Selected-target line'],
      ['det.show_prediction_line', 'Prediction line'], ['det.show_aim_radius', 'Aim-radius ring'],
      ['det.show_crosshair', 'Center crosshair']
    ];
    cards += '<section class="card">' + sectionHead('Overlay & crosshair', 'what the visible overlay draws') + '<div class="card-body">' +
      '<div class="toggles-grid">' + toggleRows(flags) + '</div>' +
      grid3([ASSIST_SLIDERS.xhair_size, ASSIST_SLIDERS.xhair_width, ASSIST_SLIDERS.xhair_period].map(sliderHtml).join('')) +
      colourRowHtml('det.crosshair_colour', 'Crosshair colour', d.crosshair_colour) +
      '</div></section>';
    return buildSettingsPage(meta, cards, 'assist', 'Save & apply');
  }

  function buildPracticeSettings(meta) {
    var cards = '';
    cards += '<section class="card">' + sectionHead('Targets', 'how the range is populated') + '<div class="card-body">' +
      grid2([PRAC_SLIDERS.radius, PRAC_SLIDERS.speed, PRAC_SLIDERS.count, PRAC_SLIDERS.duration].map(sliderHtml).join('')) +
      '</div></section>';
    cards += '<section class="card">' + sectionHead('Range & render', 'pacing and highlights') + '<div class="card-body">' +
      grid2(sliderHtml(PRAC_SLIDERS.fps_cap) + sliderHtml(PRAC_SLIDERS.aim_radius)) +
      '<div class="toggles-grid">' +
      toggleRows([['prac.show_crosshair', 'Show spinning star crosshair'], ['prac.show_aim_radius', 'Show aim-radius ring'],
        ['prac.show_labels', 'Show target labels'], ['prac.show_trails', 'Show target motion trails']]) +
      '</div></div></section>';
    cards += '<section class="card">' + sectionHead('Crosshair', 'appearance of the spinning star') + '<div class="card-body">' +
      grid3([PRAC_SLIDERS.xhair_size, PRAC_SLIDERS.xhair_width, PRAC_SLIDERS.xhair_spin].map(sliderHtml).join('')) +
      colourRowHtml('prac.crosshair_colour', 'Star colour', state.prac.crosshair_colour) +
      '</div></section>';
    return buildSettingsPage(meta, cards, 'practice', 'Save changes');
  }

  function buildDashboard(meta) {
    var actions = '<button class="btn primary" type="button" data-action="start-practice">' + icon('play', 15) + '<span>Start practice</span></button>';
    var stats = [
      ['hits', 'Hits', 'targets struck this session', '#5FD3A2'],
      ['accuracy', 'Accuracy', 'of all clicks placed', '#8F7BFF'],
      ['best', 'Best streak', 'consecutive hits in a row', '#E9B45F']
    ];
    var statHtml = stats.map(function (s) {
      return '<section class="card stat"><div class="stat-head"><i style="--tone:' + s[3] + '"></i>' + s[1] + '</div>' +
        '<b data-live="' + s[0] + '">' + liveStats()[s[0]] + '</b><span>' + s[2] + '</span></section>';
    }).join('');
    var text = sessionText();
    var card = '<div class="stats-row">' + statHtml + '</div>';
    card += '<section class="card session-card"><h2 data-live="sessTitle">' + esc(text.title) + '</h2>' +
      '<p data-live="sessDetail">' + esc(text.detail) + '</p>' +
      '<div class="progress"><i id="sessBar" style="width:0%"></i></div></section>';
    card += '<section class="card">' + sectionHead('Recent activity', 'this run') + '<div class="act-list" id="dashActivity">' + activityListHtml() + '</div></section>';
    return pageHead(meta, actions) + '<div class="page-scroll stack">' + card + '</div>';
  }

  function buildPractice(meta) {
    var s = state.session;
    var actions = '<button class="btn" type="button" data-action="stop-practice"' + (s.active || s.hits + s.misses > 0 ? '' : ' disabled') + '>Stop</button>' +
      '<button class="btn primary" type="button" data-action="start-practice">' + icon('play', 15) + '<span>' + (s.active ? 'Restart session' : 'Start session') + '</span></button>';
    var v = liveStats();
    var strip = '<section class="card stat-strip">' +
      '<div class="strip-cell"><span>Hits</span><b data-live="hits">' + v.hits + '</b></div>' +
      '<div class="strip-cell"><span>Misses</span><b data-live="misses">' + v.misses + '</b></div>' +
      '<div class="strip-cell"><span>Accuracy</span><b data-live="accuracy">' + v.accuracy + '</b></div>' +
      '<div class="strip-cell"><span>Best streak</span><b data-live="best">' + v.best + '</b></div>' +
      '<div class="strip-cell"><span>Time left</span><b data-live="timeleft">' + v.timeleft + '</b></div>' +
      '</section>';
    var canvas = '<div class="practice-canvas">' +
      '<canvas id="practiceCanvas"></canvas>' +
      '<div class="practice-empty" id="practiceEmpty">' + icon('target', 32) + '<b>The range is quiet</b><span>Start a session to warm up against moving targets.</span></div>' +
      '</div>';
    return pageHead(meta, actions) + '<div class="page-scroll fill">' + strip + canvas + '</div>';
  }

  function buildProfiles(meta, kind) {
    var list = state.profiles[kind];
    var sel = state.selected[kind];
    var name = state.names[kind];
    var label = kind === 'assist' ? 'assist' : 'practice';
    var rows = list.length
      ? list.map(function (n) {
          var binding = kind === 'assist' ? (state.games.assist[n] || '') : '';
          return '<button class="prow" type="button" data-action="select-profile" data-kind="' + kind + '" data-name="' + esc(n) + '"' + (n === sel ? ' aria-current="true"' : '') + '>' +
            icon(n === sel ? 'layers' : 'folder', 16) + '<span>' + esc(n) + (binding ? '  \u00b7  ' + esc(binding) : '') + '</span></button>';
        }).join('')
      : '<div class="empty">' + icon('layers', 28) + '<b>No ' + label + ' profiles yet</b><span>Name a configuration on the right and choose Save as to keep it here.</span></div>';
    var form = '<div class="profile-form">' +
      '<label for="profileName">Profile name</label>' +
      '<input class="field" id="profileName" type="text" data-text="names.' + kind + '" value="' + esc(name) + '" placeholder="Name this configuration" autocomplete="off" spellcheck="false">' +
      (kind === 'assist'
        ? '<label for="profileGame">Bound game process</label>' +
          '<input class="field" id="profileGame" type="text" data-text="gameInput" value="' + esc(state.gameInput || '') + '" placeholder="e.g. cs2.exe" autocomplete="off" spellcheck="false">' +
          '<button class="btn" type="button" data-action="bind-profile" data-kind="assist"' + (sel ? '' : ' disabled') + '>Bind</button>'
        : '') +
      '<button class="btn primary" type="button" data-action="save-profile" data-kind="' + kind + '">Save as</button>' +
      '<button class="btn" type="button" data-action="load-profile" data-kind="' + kind + '"' + (sel ? '' : ' disabled') + '>Load selected</button>' +
      (kind === 'practice' ? '<button class="btn" type="button" data-action="duplicate-profile" data-kind="' + kind + '"' + (sel ? '' : ' disabled') + '>Duplicate selected</button>' : '') +
      '<button class="btn" type="button" data-action="rename-profile" data-kind="' + kind + '"' + (sel ? '' : ' disabled') + '>Rename selected</button>' +
      '<button class="btn danger" type="button" data-action="delete-profile" data-kind="' + kind + '"' + (sel ? '' : ' disabled') + '>Delete selected</button>' +
      '<p class="profile-hint">' + (kind === 'assist'
        ? 'A profile keeps capture region, target selection, cursor response, keys and overlay settings together. Enter a game process such as cs2.exe and choose Save as (or Bind) so auto-switch loads this profile when that game is in front. Loading asks before replacing unsaved edits.'
        : 'Practice profiles store targets, session length, render cap and crosshair appearance. Duplicating copies the selected profile under the name in the field above.') +
      '</p></div>';
    return pageHead(meta, '') + '<div class="split">' +
      '<section class="card">' + sectionHead('Saved profiles', list.length + ' stored') + '<div class="plist">' + rows + '</div></section>' +
      '<section class="card">' + sectionHead('Store or apply', kind === 'assist' ? 'assist_profiles' : 'profiles') + form + '</section>' +
      '</div>';
  }

  function lineClass(line) {
    if (line.indexOf('PASS') === 0) return 'pass';
    if (line.indexOf('FAIL') === 0) return 'fail';
    if (line.indexOf('WARN') === 0) return 'warn';
    if (line.indexOf('INFO') === 0) return 'info';
    if (line.indexOf('Jewware diagnostics') === 0 || line.indexOf('Model-backed') === 0) return 'head';
    return '';
  }

  function buildDiagnostics(meta) {
    var has = !!state.diagnostics;
    var actions = '<button class="btn" type="button" data-action="copy-report"' + (has ? '' : ' disabled') + '>' + icon('copy', 15) + '<span>Copy report</span></button>' +
      '<button class="btn primary" type="button" data-action="run-diagnostics">' + icon('pulse', 15) + '<span>Run diagnostics</span></button>';
    var body = has
      ? '<div class="report">' + state.diagnostics.map(function (line) {
          if (!line) return '<div class="blank"></div>';
          return '<div class="' + lineClass(line) + '">' + esc(line) + '</div>';
        }).join('') + '</div>'
      : '<div class="empty" style="padding:56px 24px">' + icon('pulse', 30) + '<b>No report yet</b>' +
        '<span>Checks settings, profile storage, target scoring and CPU inference on this machine.</span>' +
        '<button class="btn primary" type="button" data-action="run-diagnostics">' + icon('pulse', 15) + '<span>Run diagnostics</span></button></div>';
    return pageHead(meta, actions) +
      '<section class="card" style="flex:1;min-height:0;display:flex;flex-direction:column">' +
      sectionHead('Diagnostic report', has ? 'also written to diagnostics.log' : 'not run yet') + body + '</section>';
  }

  var BUILDERS = {
    'assist': buildAssist,
    'assist-settings': buildAssistSettings,
    'assist-profiles': function (meta) { return buildProfiles(meta, 'assist'); },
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
      onSettingChanged('assist');
      report('Calibration complete: 0.104 counts per pixel. Save to keep it.', 1);
      rerenderPage();
      refreshStatus();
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
    rerenderPage();
    refreshStatus();
    clearTimeout(loadTimer);
    loadTimer = setTimeout(function () {
      if (state.assist.phase !== 'loading') return;
      state.assist.phase = 'running';
      state.assist.fps = 60;
      state.assist.inf = 24;
      state.assist.ms = 21;
      state.assist.det = 2;
      if (state.page === 'assist') rerenderPage();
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
    if (state.page === 'assist') rerenderPage();
    report('Assistance stopped', 0);
  }

  function pauseAssist() {
    var a = state.assist;
    if (a.phase === 'running') {
      a.phase = 'paused';
      a.aiming = false;
      a.calibrating = false;
      clearTimeout(calTimer);
      if (state.page === 'assist') rerenderPage();
      report('Assistance paused', 2);
    } else if (a.phase === 'paused') {
      a.phase = 'running';
      if (state.page === 'assist') rerenderPage();
      report('Assistance resumed', 1);
    }
  }

  // ------------------------------------------------------------------ practice canvas

  var canvasEl = null;
  var cctx = null;
  var rafId = 0;
  var pixelRatio = 1;
  var cssW = 0;
  var cssH = 0;
  var lastFrame = 0;
  var frameCounter = 0;
  var observer = null;
  var targetSeq = 0;

  function measureCanvas() {
    if (!canvasEl) return;
    var wrap = canvasEl.parentElement;
    var r = wrap.getBoundingClientRect();
    pixelRatio = Math.min(2, window.devicePixelRatio || 1);
    cssW = Math.max(1, r.width);
    cssH = Math.max(1, r.height);
    canvasEl.width = Math.round(cssW * pixelRatio);
    canvasEl.height = Math.round(cssH * pixelRatio);
  }

  function makeTarget() {
    var width = Math.max(160, cssW || 640);
    var height = Math.max(160, cssH || 420);
    var radius = state.prac.target_radius;
    var angle = Math.random() * Math.PI * 2;
    var speed = state.prac.target_speed;
    return {
      id: ++targetSeq,
      x: radius + 10 + Math.random() * Math.max(1, width - radius * 2 - 20),
      y: radius + 10 + Math.random() * Math.max(1, height - radius * 2 - 20),
      vx: Math.cos(angle) * speed,
      vy: Math.sin(angle) * speed,
      r: radius
    };
  }

  function syncTargets(reset) {
    var s = state.session;
    var want = Math.max(1, Math.round(state.prac.target_count));
    if (reset) s.targets = [];
    while (s.targets.length > want) s.targets.pop();
    while (s.targets.length < want) s.targets.push(makeTarget());
    s.targets.forEach(function (t) {
      var speed = Math.max(1, state.prac.target_speed);
      var len = Math.hypot(t.vx, t.vy) || 1;
      t.vx = (t.vx / len) * speed;
      t.vy = (t.vy / len) * speed;
      t.r = state.prac.target_radius;
    });
  }

  function startPractice() {
    state.session = { active: true, elapsed: 0, hits: 0, misses: 0, streak: 0, best: 0, targets: [], cursor: { x: -1, y: -1 } };
    syncTargets(true);
    state.statusLine = { text: 'Session running', tone: 0 };
    report('Practice session started', 0);
    if (state.page !== 'practice') go('practice');
    else rerenderPage();
    patchLive();
  }

  function stopPractice() {
    state.session.active = false;
    state.session.targets = [];
    state.statusLine = { text: 'Practice stopped.', tone: 0 };
    report('Practice stopped', 0);
    rerenderPage();
    patchLive();
  }

  function endSession() {
    state.session.active = false;
    state.session.targets = [];
    report('Practice session complete', 1);
    rerenderPage();
    patchLive();
  }

  function drawStar(ctx, cx, cy, radius, width, color, phase) {
    ctx.strokeStyle = color;
    ctx.lineWidth = width;
    ctx.lineJoin = 'round';
    for (var tri = 0; tri < 2; tri++) {
      ctx.beginPath();
      for (var i = 0; i < 3; i++) {
        var a = phase + tri * Math.PI + i * (Math.PI * 2 / 3);
        var x = cx + Math.cos(a) * radius;
        var y = cy + Math.sin(a) * radius;
        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      }
      ctx.closePath();
      ctx.stroke();
    }
  }

  function drawPractice(ts) {
    rafId = requestAnimationFrame(drawPractice);
    if (!canvasEl || !cctx) return;
    var now = ts || 0;
    var dt = lastFrame ? Math.min(0.05, (now - lastFrame) / 1000) : 0;
    lastFrame = now;
    var s = state.session;
    var p = state.prac;
    var w = cssW;
    var h = cssH;
    var ctx = cctx;
    if (w < 2 || h < 2) return;

    ctx.setTransform(pixelRatio, 0, 0, pixelRatio, 0, 0);
    ctx.clearRect(0, 0, w, h);
    ctx.fillStyle = '#06070A';
    ctx.fillRect(0, 0, w, h);
    var glowRadius = Math.max(24, Math.max(w, h) * 0.6);
    var glow = ctx.createRadialGradient(w / 2, h / 2, 1, w / 2, h / 2, glowRadius);
    glow.addColorStop(0, 'rgba(143,123,255,0.09)');
    glow.addColorStop(1, 'rgba(143,123,255,0)');
    ctx.fillStyle = glow;
    ctx.fillRect(0, 0, w, h);

    ctx.strokeStyle = '#141720';
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (var gx = 36; gx < w; gx += 36) { ctx.moveTo(gx + 0.5, 0); ctx.lineTo(gx + 0.5, h); }
    for (var gy = 36; gy < h; gy += 36) { ctx.moveTo(0, gy + 0.5); ctx.lineTo(w, gy + 0.5); }
    ctx.stroke();

    if (s.active) {
      s.elapsed += dt;
      if (s.elapsed >= state.prac.duration_seconds) { endSession(); return; }
      if (s.targets.length !== Math.max(1, Math.round(p.target_count))) syncTargets(false);
      s.targets.forEach(function (t) {
        var speed = Math.max(1, p.target_speed);
        var len = Math.hypot(t.vx, t.vy) || 1;
        t.vx = (t.vx / len) * speed;
        t.vy = (t.vy / len) * speed;
        t.r = p.target_radius;
        t.x += t.vx * dt;
        t.y += t.vy * dt;
        if (t.x < t.r + 6) { t.x = t.r + 6; t.vx = Math.abs(t.vx); }
        if (t.x > w - t.r - 6) { t.x = w - t.r - 6; t.vx = -Math.abs(t.vx); }
        if (t.y < t.r + 6) { t.y = t.r + 6; t.vy = Math.abs(t.vy); }
        if (t.y > h - t.r - 6) { t.y = h - t.r - 6; t.vy = -Math.abs(t.vy); }
      });
      frameCounter++;
      if (frameCounter % 8 === 0) patchLive();
    }

    var empty = document.getElementById('practiceEmpty');
    if (empty) empty.style.display = (!s.active && s.targets.length === 0) ? '' : 'none';

    var cur = s.cursor;
    var nearest = -1;
    var nearestDist = Infinity;
    s.targets.forEach(function (t, i) {
      var d = Math.hypot(t.x - cur.x, t.y - cur.y);
      if (d < nearestDist) { nearestDist = d; nearest = i; }
    });

    s.targets.forEach(function (t, i) {
      var hot = i === nearest && nearestDist <= Math.max(t.r * 2.6, 72);
      if (p.show_trails) {
        ctx.strokeStyle = '#2A2F40';
        ctx.lineWidth = 2;
        ctx.lineCap = 'round';
        ctx.beginPath();
        ctx.moveTo(t.x, t.y);
        ctx.lineTo(t.x - t.vx * 0.12, t.y - t.vy * 0.12);
        ctx.stroke();
      }
      if (hot) {
        var haloRadius = Math.max(12, t.r * 2.4);
        var halo = ctx.createRadialGradient(t.x, t.y, 1, t.x, t.y, haloRadius);
        halo.addColorStop(0, 'rgba(143,123,255,0.32)');
        halo.addColorStop(1, 'rgba(143,123,255,0)');
        ctx.fillStyle = halo;
        ctx.beginPath();
        ctx.arc(t.x, t.y, haloRadius, 0, Math.PI * 2);
        ctx.fill();
      }
      ctx.fillStyle = hot ? 'rgba(143,123,255,0.28)' : 'rgba(110,139,255,0.12)';
      ctx.beginPath();
      ctx.arc(t.x, t.y, t.r, 0, Math.PI * 2);
      ctx.fill();
      ctx.strokeStyle = hot ? '#BFB2FF' : '#8F7BFF';
      ctx.lineWidth = 2;
      ctx.stroke();
      ctx.fillStyle = '#EEF0F6';
      ctx.beginPath();
      ctx.arc(t.x, t.y, 3.2, 0, Math.PI * 2);
      ctx.fill();
      if (p.show_labels) {
        ctx.fillStyle = '#939AAC';
        ctx.font = '500 11px "Segoe UI", system-ui, sans-serif';
        ctx.textAlign = 'center';
        ctx.fillText('Target ' + t.id, t.x, t.y + t.r + 16);
      }
    });

    if (s.targets.length > 0 || s.active) {
      if (p.show_aim_radius && p.aim_radius > 0) {
        ctx.setLineDash([4, 5]);
        ctx.strokeStyle = 'rgba(143,123,255,0.28)';
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.arc(cur.x, cur.y, p.aim_radius, 0, Math.PI * 2);
        ctx.stroke();
        ctx.setLineDash([]);
      }
      if (p.show_crosshair) {
        var spin = Number(p.crosshair_spin);
        var phase = spin > 0 ? (now / 1000) * (Math.PI * 2 / spin) : 0;
        var colour = p.crosshair_colour < COLOURS.length ? COLOURS[p.crosshair_colour][0] : '#8f7bff';
        drawStar(ctx, cur.x, cur.y, p.crosshair_size, Math.max(1, p.crosshair_width), colour, phase);
      }
    }
  }

  function setupPracticeCanvas() {
    var el = document.getElementById('practiceCanvas');
    if (observer) { observer.disconnect(); observer = null; }
    if (!el) {
      canvasEl = null;
      cctx = null;
      if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
      return;
    }
    canvasEl = el;
    cctx = el.getContext('2d');
    measureCanvas();
    var cur = state.session.cursor;
    if (!cur || cur.x < 0 || cur.y < 0 || cur.x > cssW || cur.y > cssH) {
      state.session.cursor = { x: cssW * 0.5, y: cssH * 0.5 };
    }
    if (typeof ResizeObserver !== 'undefined') {
      observer = new ResizeObserver(measureCanvas);
      observer.observe(el.parentElement);
    }
    el.addEventListener('pointermove', function (e) {
      var r = el.getBoundingClientRect();
      state.session.cursor = { x: e.clientX - r.left, y: e.clientY - r.top };
    });
    el.addEventListener('pointerdown', function (e) {
      var r = el.getBoundingClientRect();
      var x = e.clientX - r.left;
      var y = e.clientY - r.top;
      var s = state.session;
      s.cursor = { x: x, y: y };
      if (!s.active) return;
      var hit = -1;
      s.targets.forEach(function (t, i) { if (Math.hypot(t.x - x, t.y - y) <= t.r) hit = i; });
      if (hit >= 0) {
        s.hits++;
        s.streak++;
        s.best = Math.max(s.best, s.streak);
        s.targets[hit] = makeTarget();
        state.statusLine = { text: 'Hit \u2014 nice shot.', tone: 1 };
      } else {
        s.misses++;
        s.streak = 0;
        state.statusLine = { text: 'Miss \u2014 keep going.', tone: 0 };
      }
      refreshStatus();
      patchLive();
    });
    lastFrame = 0;
    if (!rafId) rafId = requestAnimationFrame(drawPractice);
  }

  // ------------------------------------------------------------------ settings + profiles actions

  function saveAssist() {
    state.dirty.assist = false;
    report('Assist settings saved and applied', 1);
    refreshSticky('assist');
  }
  function savePractice() {
    state.dirty.practice = false;
    report('Practice settings saved', 1);
    refreshSticky('practice');
  }

  function askDefaults(kind) {
    var assist = kind === 'assist';
    openDialog({
      title: assist ? 'Restore assist defaults?' : 'Restore practice defaults?',
      message: assist ? 'Every assist setting returns to its built-in default. Current edits are replaced.'
        : 'Every practice setting returns to its built-in default. Current edits are replaced.',
      confirmLabel: 'Restore defaults',
      danger: state.dirty[kind],
      onConfirm: function () {
        if (assist) state.det = Object.assign({}, DET_DEFAULTS);
        else state.prac = Object.assign({}, PRAC_DEFAULTS);
        state.dirty[kind] = true;
        report(assist ? 'Assist settings restored to defaults. Save to keep them.'
          : 'Practice settings restored to defaults. Save to keep them.', 2);
        rerenderPage();
        refreshSticky(kind);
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

  function selectProfile(kind, name) {
    state.selected[kind] = name;
    state.names[kind] = name;
    if (kind === 'assist') state.gameInput = state.games.assist[name] || '';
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

  function profileSave(kind) {
    var name = String(state.names[kind] || '').trim();
    if (!validProfileName(name)) return;
    if (state.profiles[kind].indexOf(name) < 0) state.profiles[kind].push(name);
    state.selected[kind] = name;
    state.names[kind] = name;
    if (kind === 'assist') state.games.assist[name] = sanitizeProcess(state.gameInput);
    report(kind === 'assist' ? 'Assist profile saved' : 'Practice profile saved', 1);
    rerenderPage();
  }

  function profileBind() {
    var sel = state.selected.assist;
    if (!sel) { report('Select an assist profile first', 2); return; }
    var process = sanitizeProcess(state.gameInput);
    state.gameInput = process;
    state.games.assist[sel] = process;
    report(process ? '"' + sel + '" is now bound to ' + process : 'Game binding cleared for "' + sel + '"', 1);
    rerenderPage();
  }

  function profileLoad(kind) {
    var sel = state.selected[kind];
    if (!sel) { report('Select a profile first', 2); return; }
    var label = kind === 'assist' ? 'assist' : 'practice';
    var apply = function () {
      state.dirty[kind] = false;
      report(kind === 'assist' ? 'Assist profile loaded'
        : 'Practice profile loaded. Save settings to make it the default.', 1);
      refreshSticky(kind);
    };
    if (state.dirty[kind]) {
      openDialog({
        title: 'Discard unsaved changes?',
        message: 'Your edited ' + label + ' settings have not been saved. Loading "' + sel + '" replaces them.',
        confirmLabel: 'Load profile',
        danger: true,
        onConfirm: apply
      });
    } else {
      apply();
    }
  }

  function profileRename(kind) {
    var sel = state.selected[kind];
    if (!sel) { report('Select a profile to rename', 2); return; }
    var name = String(state.names[kind] || '').trim();
    if (!validProfileName(name)) return;
    if (name === sel) { report('Enter a different name to rename the profile', 2); return; }
    if (state.profiles[kind].indexOf(name) >= 0) { report('A profile with that name already exists', 2); return; }
    var list = state.profiles[kind];
    list[list.indexOf(sel)] = name;
    if (kind === 'assist' && state.games.assist[sel] !== undefined) {
      state.games.assist[name] = state.games.assist[sel];
      delete state.games.assist[sel];
    }
    state.selected[kind] = name;
    state.names[kind] = name;
    report(kind === 'assist' ? 'Assist profile renamed' : 'Practice profile renamed', 1);
    rerenderPage();
  }

  function profileDelete(kind) {
    var sel = state.selected[kind];
    if (!sel) return;
    openDialog({
      title: 'Delete profile?',
      message: '"' + sel + '" will be removed from the ' + (kind === 'assist' ? 'assist' : 'practice') + ' profiles folder. This cannot be undone.',
      confirmLabel: 'Delete profile',
      danger: true,
      onConfirm: function () {
        state.profiles[kind] = state.profiles[kind].filter(function (n) { return n !== sel; });
        if (kind === 'assist') delete state.games.assist[sel];
        if (state.selected[kind] === sel) { state.selected[kind] = null; state.names[kind] = ''; }
        report(kind === 'assist' ? 'Assist profile deleted' : 'Practice profile deleted', 1);
        rerenderPage();
      }
    });
  }

  function profileDuplicate(kind) {
    var sel = state.selected[kind];
    var dest = String(state.names[kind] || '').trim();
    if (!sel || !dest || dest === sel) {
      report('Select a profile and enter a different name for its copy', 2);
      return;
    }
    if (!validProfileName(dest)) return;
    if (state.profiles[kind].indexOf(dest) >= 0) { report('A profile with that name already exists', 2); return; }
    state.profiles[kind].push(dest);
    state.selected[kind] = dest;
    report('Practice profile duplicated', 1);
    rerenderPage();
  }

  // ------------------------------------------------------------------ actions

  var ACTIONS = {
    'assist-start': function () { startAssist(); },
    'assist-pause': function () { pauseAssist(); },
    'assist-stop': function () { stopAssist(); },
    'calibrate': function () { toggleCalibration(); },
    'bind-profile': function () { profileBind(); },
    'start-practice': function () { startPractice(); },
    'stop-practice': function () { stopPractice(); },
    'save-assist': function () { saveAssist(); },
    'save-practice': function () { savePractice(); },
    'defaults-assist': function () { askDefaults('assist'); },
    'defaults-practice': function () { askDefaults('practice'); },
    'run-diagnostics': function () { runDiagnostics(); },
    'copy-report': function () { copyReport(); },
    'select-profile': function (el) { selectProfile(el.dataset.kind, el.dataset.name); },
    'save-profile': function (el) { profileSave(el.dataset.kind); },
    'load-profile': function (el) { profileLoad(el.dataset.kind); },
    'rename-profile': function (el) { profileRename(el.dataset.kind); },
    'delete-profile': function (el) { profileDelete(el.dataset.kind); },
    'duplicate-profile': function (el) { profileDuplicate(el.dataset.kind); },
    'clear-activity': function () {
      state.activity = [];
      state.unread = 0;
      renderLayer();
      patchActivityLists();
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
    if (navEl) { go(navEl.dataset.nav); return; }
    var railEl = target.closest('[data-rail]');
    if (railEl) {
      var first = PAGES.filter(function (p) { return p.group === railEl.dataset.rail; })[0];
      if (first) go(first.id);
    }
  });

  // ------------------------------------------------------------------ init

  function init() {
    renderAll(false);

    var search = $('#search');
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

    $('#menuBtn').addEventListener('click', function () { setNavOpen(!state.navOpen); });
    $('#navScrim').addEventListener('click', function () { setNavOpen(false); });
    $('#bellBtn').addEventListener('click', function (e) { e.stopPropagation(); togglePanel(); });
    $('#statusPill').addEventListener('click', function () { go('assist'); });
    $('#live').addEventListener('click', function () { go('assist'); });
    $('#railStatus').addEventListener('click', function () { go('assist'); });

    document.addEventListener('keydown', function (e) {
      if (e.key !== 'Escape') return;
      if (state.popup) { closePopup(); return; }
      if (state.dialog) { closeDialog(); return; }
      if (state.notificationsOpen) { closePanel(); return; }
      if (state.navOpen) setNavOpen(false);
    });

    window.addEventListener('resize', measureCanvas);
    refreshStatus();
    patchLive();
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init);
  } else {
    init();
  }
})();
