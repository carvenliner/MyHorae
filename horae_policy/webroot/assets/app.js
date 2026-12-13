const $ = id => document.getElementById(id);
const SH = '/data/adb/modules/horae_policy/webroot/horae.sh';
const W  = '/data/adb/horae_policy';

const FACTORY_UP   = [25,27,29,31,33,35,37,39,40,41,43,45,47,49,51,53,55,57,59,61,63];
const FACTORY_DOWN = [23,25,27,29,31,33,35,37,39,40,41,43,45,47,49,51,53,55,57,59,61];
const FACTORY_HAL  = [2, 5, 7, 11, 13, 15, 20];
const HAL_MEANINGS = {
  'NONE':      '无温控限制',
  'LIGHT':     '轻度温控介入',
  'MODERATE':  '中度限频 / 限制后台活性',
  'SEVERE':    '重度限频 / 限制高刷与亮度',
  'CRITICAL':  '极重度保护 / 强制降频与清理',
  'EMERGENCY': '紧急过热保护 / 停用快充与高负载',
  'SHUTDOWN':  '硬件级过热关机保护阈值'
};
const HAL_SHORT_LABELS = {
  'NONE':      '无限制',
  'LIGHT':     '轻度',
  'MODERATE':  '中度',
  'SEVERE':    '重度',
  'CRITICAL':  '极重',
  'EMERGENCY': '紧急',
  'SHUTDOWN':  '关机'
};

let cfg = null;
let factoryCfg = null;
let tele = {};
let dirty = false;
let currentSourceMode = 'current';
let activeFittingZone = 'front';
let userCustomHue = false;

/* ==================== Monet 动态取色算法 (ARGB Hex -> HSL Tonal Spot) ==================== */
function hexToHue(hexStr) {
  let clean = String(hexStr).replace(/^#/, '').trim();
  if (clean.length === 8) clean = clean.slice(2);
  if (clean.length !== 6) return null;
  const r = parseInt(clean.slice(0, 2), 16) / 255;
  const g = parseInt(clean.slice(2, 4), 16) / 255;
  const b = parseInt(clean.slice(4, 6), 16) / 255;
  const max = Math.max(r, g, b), min = Math.min(r, g, b);
  if (max === min) return null;
  let h = 0;
  const d = max - min;
  switch (max) {
    case r: h = (g - b) / d + (g < b ? 6 : 0); break;
    case g: h = (b - r) / d + 2; break;
    case b: h = (r - g) / d + 4; break;
  }
  return Math.round(h * 60);
}

/* ==================== 界面风格管理（MD4 表现力 / 液态玻璃） ==================== */
const UI_STYLE_KEY = 'horae_ui_style';
let _lgWallpaperBooted = false;

function getUiStylePref() {
  try {
    return localStorage.getItem(UI_STYLE_KEY) === 'glass' ? 'glass' : 'md4';
  } catch (e) {
    return 'md4';
  }
}

function applyUiStyle(style) {
  const normalized = style === 'glass' ? 'glass' : 'md4';
  document.documentElement.setAttribute('data-ui-style', normalized);
  const badge = $('uiStyleBadge');
  if (badge) badge.textContent = normalized === 'md4' ? 'MD4 表现力' : '液态玻璃';
  const btnGlass = $('btnUiStyleGlass');
  const btnMd4 = $('btnUiStyleMd4');
  if (btnGlass) btnGlass.classList.toggle('active', normalized === 'glass');
  if (btnMd4) btnMd4.classList.toggle('active', normalized === 'md4');
  const wallRow = $('lgWallRow');
  const wallTuning = $('lgWallTuning');
  if (wallRow) wallRow.style.display = normalized === 'glass' ? '' : 'none';
  if (wallTuning) {
    wallTuning.style.display = (normalized === 'glass' && document.body.classList.contains('has-wallpaper')) ? '' : 'none';
  }
}

function setUiStylePref(style) {
  const normalized = style === 'glass' ? 'glass' : 'md4';
  try {
    localStorage.setItem(UI_STYLE_KEY, normalized);
  } catch (e) {}
  applyUiStyle(normalized);
  if (normalized === 'glass' && !_lgWallpaperBooted && typeof lgBootWallpaperOnce === 'function') {
    lgBootWallpaperOnce();
  }
  toast(normalized === 'md4' ? '已切换至 MD4 (Material Expressive) 主题' : '已切换至液态玻璃主题');
}

function updateAppearanceControls() {
  applyUiStyle(getUiStylePref());
  let savedTheme = 'auto';
  try {
    const t = localStorage.getItem('horae_theme');
    if (t === 'light' || t === 'dark') savedTheme = t;
  } catch (e) {}
  ['auto', 'light', 'dark'].forEach(m => {
    const btn = $('btnTheme' + m.charAt(0).toUpperCase() + m.slice(1));
    if (btn) btn.classList.toggle('tonal-primary', savedTheme === m);
  });

  const autoBtn = $('btnMonetAuto');
  if (autoBtn) autoBtn.classList.toggle('tonal-primary', !userCustomHue);
  const curHue = parseInt(document.documentElement.style.getPropertyValue('--seed-h') || '216', 10);
  document.querySelectorAll('.swatch[data-hue]').forEach(el => {
    const h = parseInt(el.getAttribute('data-hue'), 10);
    el.classList.toggle('active', userCustomHue && h === curHue);
  });
}

function setMonetHue(h, label, isAuto = false) {
  document.documentElement.style.setProperty('--seed-h', h);
  if (!isAuto) {
    userCustomHue = true;
    try { localStorage.setItem('horae_monet_hue', String(h)); } catch (e) {}
  }
  const lbl = $('monetLabel');
  if (lbl) lbl.textContent = `${label} (${h}°)`;
  updateAppearanceControls();
}

function resetMonetAuto() {
  userCustomHue = false;
  try { localStorage.removeItem('horae_monet_hue'); } catch (e) {}
  const sysHue = tele.monet_seed ? hexToHue(tele.monet_seed) : null;
  const h = sysHue !== null ? sysHue : 216;
  const tag = tele.monet_seed ? `系统壁纸 #${tele.monet_seed.slice(-6)}` : '系统壁纸';
  setMonetHue(h, tag, true);
  toast('已切换为系统壁纸莫奈自动取色');
}

/* ==================== 外观深浅色切换 ==================== */
function applyThemeMode(mode) {
  document.documentElement.setAttribute('data-theme', mode);
}

function setThemePref(pref) {
  try {
    if (pref === 'auto') {
      localStorage.removeItem('horae_theme');
      const isNight = tele.ui_night_mode ? (tele.ui_night_mode === '2') : (window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches);
      applyThemeMode(isNight ? 'dark' : 'light');
      toast('已设为跟随系统深浅色模式');
    } else {
      localStorage.setItem('horae_theme', pref);
      applyThemeMode(pref);
      toast(pref === 'dark' ? '已切换至深色模式' : '已切换至浅色模式');
    }
  } catch (e) {}
  updateAppearanceControls();
}

(function initThemeAndMonet() {
  applyUiStyle(getUiStylePref());
  try {
    const savedTheme = localStorage.getItem('horae_theme');
    if (savedTheme === 'dark' || savedTheme === 'light') {
      applyThemeMode(savedTheme);
    } else if (window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches) {
      applyThemeMode('dark');
    }
    const savedHue = localStorage.getItem('horae_monet_hue');
    if (savedHue !== null && savedHue !== '') {
      const h = parseInt(savedHue, 10);
      if (Number.isFinite(h) && h >= 0 && h <= 360) {
        userCustomHue = true;
        document.documentElement.style.setProperty('--seed-h', h);
        const lbl = $('monetLabel');
        if (lbl) lbl.textContent = `自定义色 (${h}°)`;
      }
    }
  } catch (e) {}
  setTimeout(updateAppearanceControls, 0);
})();

/* ==================== Shell 执行封装 ==================== */
let _cbId = 0;
function runShell(cmd) {
  return new Promise(resolve => {
    const done = (err, stdout, stderr) => {
      if (err) {
        resolve({ ok: false, txt: (stdout || '') + (stderr || '') || ('exit=' + err) });
      } else {
        resolve({ ok: true, txt: stdout || '' });
      }
    };
    try {
      if (window.ksu && typeof window.ksu.exec === 'function') {
        const cbName = '__horae_cb_' + (++_cbId) + '_' + Date.now();
        window[cbName] = (errno, stdout, stderr) => {
          delete window[cbName];
          done(errno, stdout, stderr);
        };
        window.ksu.exec(cmd, '{}', cbName);
      } else if (typeof window.exec === 'function' && window.exec !== runShell) {
        window.exec(cmd, done);
      } else {
        resolve({ ok: false, txt: '未检测到 KernelSU WebUI 执行环境' });
      }
    } catch (e) {
      resolve({ ok: false, txt: 'Exec Exception: ' + e.message });
    }
  });
}

function q(s) { return "'" + String(s).replace(/'/g, "'\\''") + "'"; }
const sh  = (act, args) => runShell('sh ' + SH + ' ' + act + (args ? ' ' + args : ''));
const raw = cmd => runShell(cmd);

function toast(msg, ms = 2400) {
  const t = $('toast');
  t.textContent = msg;
  t.classList.add('show');
  clearTimeout(t._timer);
  t._timer = setTimeout(() => t.classList.remove('show'), ms);
}

function logOut(txt) {
  if ($('outLog')) $('outLog').textContent = txt;
}

/* ==================== HoraeConfig::updateJson 深度合并 ==================== */
function deepMergeHorae(target, source) {
  if (!source || typeof source !== 'object') return target;
  for (const k of Object.keys(source)) {
    const sv = source[k];
    const tv = target[k];
    if (sv && typeof sv === 'object' && !Array.isArray(sv) && tv && typeof tv === 'object' && !Array.isArray(tv)) {
      deepMergeHorae(tv, sv);
    } else {
      target[k] = JSON.parse(JSON.stringify(sv));
    }
  }
  return target;
}

async function buildTrueFactoryConfig() {
  const [rBase, rTarget] = await Promise.all([sh('dump_base'), sh('dump_target')]);
  if (!rBase.ok || !rBase.txt.trim()) throw new Error('读取基础层 horae.conf 失败');
  const baseObj = JSON.parse(rBase.txt);
  if (rTarget.ok && rTarget.txt.trim()) {
    try {
      const targetObj = JSON.parse(rTarget.txt);
      const prj = tele.project || '23101';
      if (targetObj[prj] && typeof targetObj[prj] === 'object') {
        deepMergeHorae(baseObj, targetObj[prj]);
      } else {
        const firstPrj = Object.keys(targetObj).find(k => /^\d+$/.test(k));
        if (firstPrj) deepMergeHorae(baseObj, targetObj[firstPrj]);
      }
    } catch (e) {
      console.warn('合并 target 层警告:', e);
    }
  }
  factoryCfg = JSON.parse(JSON.stringify(baseObj));
  return baseObj;
}

/* ==================== 实时拟合壳温 -> 温控档位状态机 (还原 HoraeThermalStatus::onShellTempChanged) ==================== */
let _lastMatchedLvlIdx = null;
let _teleTimer = null;
let _teleLoading = false;

function computeLiveThermalLevel(resetHyst = false) {
  const tVal = parseFloat(tele.temp_celsius);
  const tm = cfg?.thermal_status_model;
  const up = tm?.temp_threshold || [];
  const dn = tm?.temp_threshold_down || [];
  const st = tm?.thermal_status || [];

  if (isNaN(tVal) || up.length === 0) {
    const rawLv = parseInt(tele.throttling_level, 10);
    return isNaN(rawLv) ? null : rawLv;
  }

  if (resetHyst || _lastMatchedLvlIdx === null || _lastMatchedLvlIdx < 0 || _lastMatchedLvlIdx >= up.length) {
    let idx = 0;
    for (let i = up.length - 1; i >= 1; i--) {
      if (tVal >= up[i]) {
        idx = i;
        break;
      }
    }
    _lastMatchedLvlIdx = idx;
  } else {
    const curIdx = _lastMatchedLvlIdx;
    const nextUp = (curIdx + 1 < up.length) ? up[curIdx + 1] : Infinity;
    const curDn  = (curIdx > 0) ? (dn[curIdx] !== undefined ? dn[curIdx] : (up[curIdx] - 2)) : -Infinity;

    if (tVal >= nextUp) {
      for (let i = up.length - 1; i > curIdx; i--) {
        if (tVal >= up[i]) {
          _lastMatchedLvlIdx = i;
          break;
        }
      }
    } else if (tVal <= curDn) {
      let nextIdx = 0;
      for (let i = curIdx - 1; i >= 1; i--) {
        const d = dn[i] !== undefined ? dn[i] : (up[i] - 2);
        if (tVal > d) {
          nextIdx = i;
          break;
        }
      }
      _lastMatchedLvlIdx = nextIdx;
    }
  }

  return st[_lastMatchedLvlIdx] !== undefined ? st[_lastMatchedLvlIdx] : (_lastMatchedLvlIdx - 1);
}

function computeLiveHalSeverity(curLvl) {
  if (curLvl === null || isNaN(curLvl)) return null;
  const halTrip = cfg?.thermal_hal_status_trip || factoryCfg?.thermal_hal_status_trip;
  const halSt = Array.isArray(halTrip?.thermal_status) && halTrip.thermal_status.length
    ? halTrip.thermal_status
    : FACTORY_HAL;
  const halDecs = Array.isArray(halTrip?.thermal_decs) && halTrip.thermal_decs.length
    ? halTrip.thermal_decs
    : ['NONE', 'LIGHT', 'MODERATE', 'SEVERE', 'CRITICAL', 'EMERGENCY', 'SHUTDOWN'];
  let idx = 0;
  for (let i = Math.min(halSt.length, halDecs.length) - 1; i >= 1; i--) {
    if (curLvl >= halSt[i]) {
      idx = i;
      break;
    }
  }
  return { idx, dec: halDecs[idx] || 'NONE' };
}

function updateLiveHalDom(curLvl) {
  const el = $('dHal');
  if (!el) return;
  const cell = $('dHalCell');
  const sev = computeLiveHalSeverity(curLvl);
  if (!sev) {
    el.textContent = '--';
    el.style.color = '';
    if (cell) cell.title = '';
    return;
  }
  el.textContent = HAL_SHORT_LABELS[sev.dec] || sev.dec;
  el.style.color = sev.idx >= 3
    ? 'var(--md-error)'
    : sev.idx >= 1
      ? 'var(--md-warn)'
      : 'var(--md-primary)';
  if (cell) {
    cell.title = `${sev.dec}${HAL_MEANINGS[sev.dec] ? ' · ' + HAL_MEANINGS[sev.dec] : ''}`;
  }
}

function updateHoraeStatusDot(isErr = false) {
  const dot = $('horaeStatusDot');
  if (!dot) return;
  if (isErr) {
    dot.className = 'status-dot err';
    dot.title = 'Horae 状态检测异常';
    dot.setAttribute('aria-label', 'Horae 状态检测异常');
    return;
  }
  const hasPid = !!(tele.horae_pid && tele.horae_pid !== '0');
  const procAlive = ('horae_pid' in tele) ? hasPid : (tele.service === 'running');
  const isDep = tele.overlay_state === 'deployed';
  if (procAlive && isDep) {
    dot.className = 'status-dot ok';
    const msg = `Horae 运行中 (PID ${tele.horae_pid || '-'}) · 自定义覆盖生效`;
    dot.title = msg;
    dot.setAttribute('aria-label', msg);
  } else if (procAlive) {
    dot.className = 'status-dot warn';
    const msg = `Horae 运行中 (PID ${tele.horae_pid || '-'}) · 开关未打开（原厂默认）`;
    dot.title = msg;
    dot.setAttribute('aria-label', msg);
  } else {
    dot.className = 'status-dot err';
    const msg = isDep ? '官方 Horae 进程未运行（自定义覆盖未生效）' : '官方 Horae 进程未运行';
    dot.title = msg;
    dot.setAttribute('aria-label', msg);
  }
}

function updateLiveLevelDom(resetHyst = false) {
  const curLvl = computeLiveThermalLevel(resetHyst);
  const dLevelEl = $('dLevel');
  if (dLevelEl) {
    dLevelEl.textContent = (curLvl !== null && !isNaN(curLvl)) ? ('Lv.' + curLvl) : 'Lv.-';
    dLevelEl.style.color = (curLvl !== null && curLvl >= 7)
      ? 'var(--md-error)'
      : (curLvl !== null && curLvl >= 3)
        ? 'var(--md-warn)'
        : 'var(--md-primary)';
  }
  updateLiveHalDom(curLvl);

  document.querySelectorAll('.lvl-row[data-row-lvl]').forEach(row => {
    const rowLvl = parseInt(row.getAttribute('data-row-lvl'), 10);
    const isCur = (curLvl !== null && !isNaN(curLvl) && rowLvl === curLvl);
    row.classList.toggle('active-lvl', isCur);
    const pill = row.querySelector('[data-cur-pill]');
    if (pill) {
      pill.style.display = isCur ? 'inline-flex' : 'none';
    }
  });
  return curLvl;
}

/* ==================== 实时遥测刷新 & 莫奈种子色自动同步 ==================== */
async function refreshTelemetry(silent = false) {
  if (_teleLoading) return;
  _teleLoading = true;
  try {
    const r = await sh('status');
    if (!r.ok) {
      updateHoraeStatusDot(true);
      if (!silent) logOut(r.txt);
      return;
    }
    const m = {};
    r.txt.trim().split('\n').forEach(line => {
      const i = line.indexOf('=');
      if (i > 0) m[line.slice(0, i).trim()] = line.slice(i + 1).trim();
    });
    tele = m;

    // 自动提取系统壁纸莫奈取色种子 (如 ff0066ff)
    if (!userCustomHue && m.monet_seed) {
      const sysHue = hexToHue(m.monet_seed);
      if (sysHue !== null) {
        setMonetHue(sysHue, `系统壁纸 (#${m.monet_seed.slice(-6)})`, true);
      }
    }
    // 若用户未手动锁死深浅色，自动同步 Android 系统夜间模式 (ui_night_mode=2 为深色)
    try {
      if (!localStorage.getItem('horae_theme') && m.ui_night_mode) {
        applyThemeMode(m.ui_night_mode === '2' ? 'dark' : 'light');
      }
    } catch (e) {}

    $('dTemp').textContent = (m.temp_celsius && m.temp_celsius !== 'N/A') ? (m.temp_celsius + ' °C') : '-- °C';
    const tVal = parseFloat(m.temp_celsius);
    $('dTemp').style.color = tVal >= 45 ? 'var(--md-error)' : tVal >= 39 ? 'var(--md-warn)' : 'var(--md-primary)';

    updateSourceIndicator();

    $('dMeta').textContent = `${m.model || 'Device'} · ${m.platform || 'SoC'} · Project ${m.project || '--'}`;

    updateLiveLevelDom(false);
    syncFittingOffsetSliderDisplay();
  } finally {
    _teleLoading = false;
  }
}

let thrSourceMode = 'current';
let fitSourceMode = 'current';

function updateSourceIndicator() {
  const isDep = tele.overlay_state === 'deployed';
  updateHoraeStatusDot(false);
  const sw = $('horaeEnableSwitch');
  if (sw && !sw.disabled) sw.checked = isDep;
  const tCur = $('thrBtnSrcCurrent');
  const tFac = $('thrBtnSrcFactory');
  if (tCur) {
    tCur.classList.toggle('active', thrSourceMode !== 'factory');
    tCur.classList.toggle('live-on', isDep);
  }
  if (tFac) {
    tFac.classList.toggle('active', thrSourceMode === 'factory');
    tFac.classList.toggle('live-on', !isDep);
  }
  const fCur = $('fitBtnSrcCurrent');
  const fFac = $('fitBtnSrcFactory');
  if (fCur) {
    fCur.classList.toggle('active', fitSourceMode !== 'factory');
    fCur.classList.toggle('live-on', isDep);
  }
  if (fFac) {
    fFac.classList.toggle('active', fitSourceMode === 'factory');
    fFac.classList.toggle('live-on', !isDep);
  }
}

async function toggleHoraeEnable(checked) {
  const sw = $('horaeEnableSwitch');
  if (sw) sw.disabled = true;
  try {
    if (checked) {
      await deployConfig();
    } else {
      const r = await sh('rollback');
      logOut(r.txt);
      dirty = false;
      await refreshTelemetry();
      toast('已关闭自定义温控，已还原原厂配置');
    }
  } finally {
    if (sw) sw.disabled = false;
    updateSourceIndicator();
  }
}

function startTelemetryPolling() {
  if (_teleTimer) clearTimeout(_teleTimer);
  const loop = async () => {
    await refreshTelemetry(true);
    _teleTimer = setTimeout(loop, 2000);
  };
  _teleTimer = setTimeout(loop, 2000);
}

function hasRealFittingModel(obj) {
  const c = obj?.shell_temp_fitting_model?.default?.temp_model?.front?.coefficient;
  return Array.isArray(c) && !(c.length <= 2 && c[0] === 1 && c[1] === 0);
}

/* ==================== 载入配置 ==================== */
async function reloadSectionSource(section, mode) {
  try {
    if (!factoryCfg) await buildTrueFactoryConfig();
    if (!cfg) await reloadSource('current');

    let srcObj = null;
    if (mode === 'factory') {
      srcObj = factoryCfg;
    } else {
      const r = await sh('dump');
      if (!r.ok || !r.txt.trim()) throw new Error(r.txt || 'dump 失败');
      srcObj = JSON.parse(r.txt);
      if (hasRealFittingModel(factoryCfg) && !hasRealFittingModel(srcObj)) {
        srcObj.shell_temp_fitting_model = JSON.parse(JSON.stringify(factoryCfg.shell_temp_fitting_model));
      }
    }

    if (section === 'thresholds') {
      thrSourceMode = mode;
      if (srcObj.thermal_status_model) {
        cfg.thermal_status_model = JSON.parse(JSON.stringify(srcObj.thermal_status_model));
      }
      if (srcObj.thermal_hal_status_trip) {
        cfg.thermal_hal_status_trip = JSON.parse(JSON.stringify(srcObj.thermal_hal_status_trip));
      }
      _lastMatchedLvlIdx = null;
      renderThresholdsTable();
      renderHalAndReport();
      toast(mode === 'factory' ? '温控阈值已载入原厂基准（不影响壳温拟合）' : '温控阈值已切换为当前配置');
    } else if (section === 'fitting') {
      fitSourceMode = mode;
      if (srcObj.shell_temp_fitting_model) {
        cfg.shell_temp_fitting_model = JSON.parse(JSON.stringify(srcObj.shell_temp_fitting_model));
      }
      renderFittingModels();
      toast(mode === 'factory' ? '壳温拟合已载入原厂基准（不影响温控阈值）' : '壳温拟合已切换为当前配置');
    }
    dirty = true;
    validateConfig();
    updateSourceIndicator();
  } catch (e) {
    toast('切换配置源失败: ' + e.message, 3200);
  }
}

async function reloadSource(mode) {
  currentSourceMode = mode;
  thrSourceMode = mode;
  fitSourceMode = mode;
  updateSourceIndicator();
  try {
    if (!factoryCfg) {
      await buildTrueFactoryConfig();
    }
    const isNewPlatform = hasRealFittingModel(factoryCfg) || tele.has_target_conf === '1';

    if (mode === 'factory') {
      cfg = JSON.parse(JSON.stringify(factoryCfg));
      dirty = true;
      toast(isNewPlatform ? '已载入合并 ODM 拟合系数后的原厂基准配置' : '已载入原厂基础配置 (旧平台兼容模式)');
    } else {
      const r = await sh('dump');
      if (!r.ok || !r.txt.trim()) throw new Error(r.txt || 'dump 失败');
      const parsed = JSON.parse(r.txt);
      if (hasRealFittingModel(factoryCfg) && !hasRealFittingModel(parsed)) {
        // 新平台若当前覆盖层缺失拟合模型，优先用原厂 ODM 拟合模型无损修复
        parsed.shell_temp_fitting_model = JSON.parse(JSON.stringify(factoryCfg.shell_temp_fitting_model));
        if (factoryCfg.thermal_hal_status_trip) {
          parsed.thermal_hal_status_trip = JSON.parse(JSON.stringify(factoryCfg.thermal_hal_status_trip));
        }
        if (factoryCfg.ambient_model_version) {
          parsed.ambient_model_version = JSON.parse(JSON.stringify(factoryCfg.ambient_model_version));
        }
        toast('检测到当前配置缺失新平台拟合模型，已自动修复补全');
        dirty = true;
      } else {
        dirty = false;
      }
      cfg = parsed;
      _deployedConstCoeffAvg = getAvgConstCoeff(parsed);
    }
    _lastMatchedLvlIdx = null;
    renderAll();
    updateSourceIndicator();
    logOut(`已载入 [${mode === 'factory' ? '原厂基准配置' : '当前生效配置'}]，平台模式: ${isNewPlatform ? '新平台(ODM合并)' : '旧平台(单配置兼容)'}，JSON 体积: ${JSON.stringify(cfg).length} 字节`);
  } catch (e) {
    toast('载入配置失败: ' + e.message, 3200);
    logOut('载入错误: ' + e.stack);
  }
}

/* ==================== UI 渲染总控 & 传感器 2.5s 无阻塞自动轮询 ==================== */
let _sensorTimer = null;
let _sensorPollingActive = false;
let _sensorLoading = false;
let _latestZoneMap = {};
let _renderedSensorKeys = '';

function startSensorPolling() {
  stopSensorPolling();
  _sensorPollingActive = true;
  const tick = async () => {
    if (!_sensorPollingActive) return;
    await loadLiveZones(true);
    if (_sensorPollingActive) {
      _sensorTimer = setTimeout(tick, 2500);
    }
  };
  tick();
}

function stopSensorPolling() {
  _sensorPollingActive = false;
  if (_sensorTimer) {
    clearTimeout(_sensorTimer);
    _sensorTimer = null;
  }
}

let _navSuppressClick = false;
let _paneWorkTimer = null;

const _bgTasks = new Map();

function getActivePaneId() {
  const el = document.querySelector('.tab-pane.active');
  return el ? el.id : 'paneThresholds';
}

function syncBgTaskBanner() {
  const banner = $('bgTaskBanner');
  const txt = $('bgTaskText');
  if (!banner || !txt) return;
  if (_bgTasks.size > 0) {
    const firstLabel = _bgTasks.values().next().value;
    txt.textContent = _bgTasks.size > 1 ? `${firstLabel} (+${_bgTasks.size - 1})` : firstLabel;
    banner.classList.add('show');
  } else {
    banner.classList.remove('show');
  }
}

function syncFabState() {
  const paneId = getActivePaneId();
  const meta = PANE_DEPLOY_META[paneId] || PANE_DEPLOY_META.paneThresholds;
  const fab = $('fabDeploy');
  const fabTxt = $('fabText');
  const activeTaskLabel = _bgTasks.get(paneId);

  if (fab) {
    fab.disabled = Boolean(activeTaskLabel);
    const isDirty = (paneId === 'paneCharging')
      ? Boolean(chgIsDirty || _chgSwitchesDirty)
      : (paneId === 'paneOther' ? false : Boolean(dirty));
    fab.classList.toggle('is-dirty', !activeTaskLabel && isDirty);
  }
  if (fabTxt) {
    fabTxt.textContent = activeTaskLabel || `部署${meta.name}`;
  }
  syncBgTaskBanner();
}

function beginBgTask(paneId, label) {
  if (_bgTasks.has(paneId)) return false;
  _bgTasks.set(paneId, label);
  syncFabState();
  return true;
}

function endBgTask(paneId) {
  _bgTasks.delete(paneId);
  syncFabState();
}

function switchPane(paneId, btn, fromDrag) {
  if (_navSuppressClick && !fromDrag) return;
  if (paneId === 'paneFitting' && !isFittingSupported()) {
    toast('当前机型不支持壳温拟合模型');
    if (fromDrag) {
      const curActive = document.querySelector('.md-nav-item.active');
      if (curActive) {
        navPillSpringTo(Number(curActive.dataset.idx || 0));
      }
    }
    return;
  }
  if (_paneWorkTimer) {
    clearTimeout(_paneWorkTimer);
    _paneWorkTimer = null;
  }

  document.querySelectorAll('.tab-pane').forEach(el => el.classList.remove('active'));
  document.querySelectorAll('.md-nav-item').forEach(el => el.classList.remove('active'));
  $(paneId).classList.add('active');
  btn.classList.add('active');

  const statusCard = $('horaeStatusCard');
  if (statusCard) {
    statusCard.style.display = (paneId === 'paneCharging' || paneId === 'paneRecords' || paneId === 'paneOther' || paneId === 'paneSystem') ? 'none' : '';
  }
  const fabWrap = document.querySelector('.md-fab-wrap');
  if (fabWrap) {
    fabWrap.style.display = (paneId === 'paneRecords' || paneId === 'paneSystem') ? 'none' : '';
  }
  syncFabState();

  navPillSpringTo(Number(btn.dataset.idx || 0), fromDrag ? _navLastDragVel : null);

  window.scrollTo(0, 0);

  if (paneId !== 'paneFitting') stopSensorPolling();
  if (paneId !== 'paneCharging') chgStopPolling();
  if (paneId !== 'paneRecords') chgRecStopPolling();

  const delay = (paneId === 'paneCharging' && chgInited) ? 16 : 60;
  _paneWorkTimer = setTimeout(() => {
    _paneWorkTimer = null;
    if (paneId === 'paneFitting') {
      if (_fittingDirty) {
        _fittingDirty = false;
        renderFittingModels();
      }
      startSensorPolling();
    } else if (paneId === 'paneSystem') {
      chgEnsureInit();
      chgRefreshStatus();
      if (chgParsedSections.length > 0) chgSyncRawFromUi(true);
      loadBackups();
      sysRefreshCpulimit();
    } else if (paneId === 'paneCharging') {
      chgEnsureInit();
      chgStartPolling();
      chgMaybeShowFirstTip();
    } else if (paneId === 'paneRecords') {
      chgRecStartPolling();
    } else if (paneId === 'paneOther') {
      otherRefreshStatus();
    }
  }, delay);
}

const PANE_DEPLOY_META = {
  paneThresholds: { name: '温控阈值', action: () => deploySection('thresholds') },
  paneFitting:    { name: '壳温拟合', action: () => deploySection('fitting') },
  paneCharging:   { name: '充电控制', action: () => chgSaveAndReload() },
  paneRecords:    { name: '充电记录', action: () => chgRecRefresh() },
  paneOther:      { name: '其他温控', action: () => otherApplyFpsgo() },
  paneSystem:     { name: '设置', action: () => hotReload() },
};

function onFabClick() {
  const paneId = getActivePaneId();
  if (_bgTasks.has(paneId)) return;
  const meta = PANE_DEPLOY_META[paneId] || PANE_DEPLOY_META.paneThresholds;
  meta.action();
}

/* ==================== 底部导航玻璃滑块二阶弹簧物理引擎（按住放大折射 + 速度果冻形变 + 边缘橡皮筋） ==================== */
let _navSpringPos = 0;
let _navSpringVel = 0;
let _navSpringTarget = 0;
let _navScale = 1;
let _navScaleVel = 0;
let _navScaleTarget = 1;
let _navSpringRaf = 0;
let _navSpringLastTs = 0;
let _navLastDragVel = 0;

function navPillApplyTransform(pos, sx, sy) {
  const pill = $('navPill');
  if (!pill) return;
  pill.style.transform = `translate3d(${(pos * 100).toFixed(3)}%, 0, 0) scale(${sx.toFixed(4)}, ${sy.toFixed(4)})`;
}

/* ==================== 液态玻璃光学折射透镜（参照 SukiSU Nova / AndroidLiquidGlass） ==================== */
let _navLensReady = false;
let _navLensKey = '';
let _navLensActive = false;

function navPillIsChromium() {
  try {
    if (navigator.userAgentData && Array.isArray(navigator.userAgentData.brands)) {
      if (navigator.userAgentData.brands.some(b => /Chrom|Edge/i.test(b.brand))) return true;
    }
  } catch (_) {}
  return /Chrome\//i.test(navigator.userAgent || '');
}

function navPillEnsureLensFilter() {
  if (!navPillIsChromium()) return false;
  const pill = $('navPill');
  if (!pill) return false;
  const rect = pill.getBoundingClientRect();
  const w = Math.max(48, Math.round(rect.width));
  const h = Math.max(36, Math.round(rect.height));
  const key = `${w}x${h}`;
  const existing = document.getElementById('navLiquidLens');
  if (_navLensReady && _navLensKey === key && existing && existing.isConnected) return true;

  /* 2x 超采样烘焙圆角胶囊 SDF 边缘折射法线置换图（中心零畸变，边缘模拟真实凸透镜折射） */
  const ss = 2;
  const mw = w * ss;
  const mh = h * ss;
  const cvs = document.createElement('canvas');
  cvs.width = mw;
  cvs.height = mh;
  const ctx = cvs.getContext('2d');
  if (!ctx) return false;

  const img = ctx.createImageData(mw, mh);
  const data = img.data;
  const r = h * 0.5;
  const hx = w * 0.5 - r;
  const bevel = Math.min(r * 0.72, 18);
  const maxDisp = Math.min(22, Math.max(14, h * 0.34));
  const scale = maxDisp * 2;
  const bias = scale * (128 / 255 - 0.5);

  for (let py = 0; py < mh; py++) {
    const y = (py + 0.5) / ss - h * 0.5;
    for (let px = 0; px < mw; px++) {
      const x = (px + 0.5) / ss - w * 0.5;
      /* 圆角胶囊有符号距离与精确外法线 */
      const qx = Math.max(Math.abs(x) - hx, 0);
      const qy = Math.abs(y);
      const len = Math.hypot(qx, qy);
      const distIn = Math.max(0, r - len);

      let dx = 0;
      let dy = 0;
      if (distIn < bevel && len > 1e-4) {
        const nx = (qx > 0 ? Math.sign(x) * (qx / len) : 0);
        const ny = Math.sign(y) * (qy / len);
        /* 凸透镜边缘非线性折光：越靠近玻璃边缘弯曲越陡，向中心平滑归零 */
        const t = 1 - distIn / bevel;
        const mag = (t * t * (0.45 + 0.55 * t)) * maxDisp;
        dx = -nx * mag;
        dy = -ny * mag;
      }

      const idx = (py * mw + px) * 4;
      data[idx]     = Math.max(0, Math.min(255, Math.round(255 * (0.5 + (dx - bias) / scale))));
      data[idx + 1] = Math.max(0, Math.min(255, Math.round(255 * (0.5 + (dy - bias) / scale))));
      data[idx + 2] = 128;
      data[idx + 3] = 255;
    }
  }
  ctx.putImageData(img, 0, 0);
  const dataUrl = cvs.toDataURL('image/png');

  let svg = document.getElementById('navLiquidLensSvg');
  if (!svg || !svg.isConnected) {
    svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    svg.id = 'navLiquidLensSvg';
    svg.setAttribute('aria-hidden', 'true');
    svg.style.cssText = 'position:fixed;width:0;height:0;pointer-events:none;overflow:hidden';
    document.body.appendChild(svg);
  }
  const sR = (scale * 1.14).toFixed(2);
  const sG = scale.toFixed(2);
  const sB = (scale * 0.86).toFixed(2);
  svg.innerHTML = `
    <defs>
      <filter id="navLiquidLens" x="-22%" y="-35%" width="144%" height="170%" color-interpolation-filters="sRGB">
        <feImage href="${dataUrl}" x="0" y="0" width="${w}" height="${h}" preserveAspectRatio="none" result="dispMap"/>
        <feDisplacementMap in="SourceGraphic" in2="dispMap" scale="${sR}" xChannelSelector="R" yChannelSelector="G" result="dR"/>
        <feColorMatrix in="dR" type="matrix" values="1 0 0 0 0  0 0 0 0 0  0 0 0 0 0  0 0 0 1 0" result="chR"/>
        <feDisplacementMap in="SourceGraphic" in2="dispMap" scale="${sG}" xChannelSelector="R" yChannelSelector="G" result="dG"/>
        <feColorMatrix in="dG" type="matrix" values="0 0 0 0 0  0 1 0 0 0  0 0 0 0 0  0 0 0 1 0" result="chG"/>
        <feDisplacementMap in="SourceGraphic" in2="dispMap" scale="${sB}" xChannelSelector="R" yChannelSelector="G" result="dB"/>
        <feColorMatrix in="dB" type="matrix" values="0 0 0 0 0  0 0 0 0 0  0 0 1 0 0  0 0 0 1 0" result="chB"/>
        <feBlend in="chR" in2="chG" mode="screen" result="chRG"/>
        <feBlend in="chRG" in2="chB" mode="screen" result="lensRGB"/>
      </filter>
    </defs>`;
  _navLensReady = true;
  _navLensKey = key;
  return true;
}

function navPillSetLensActive(on) {
  const pill = $('navPill');
  if (!pill) return;
  const isMd4 = document.documentElement.dataset.uiStyle === 'md4';
  const want = !!(on && !isMd4);
  if (want === _navLensActive) return;
  _navLensActive = want;
  if (want && navPillEnsureLensFilter()) {
    pill.style.backdropFilter = 'url(#navLiquidLens) brightness(1.06) saturate(135%)';
    pill.style.webkitBackdropFilter = 'url(#navLiquidLens) brightness(1.06) saturate(135%)';
  } else {
    pill.style.backdropFilter = '';
    pill.style.webkitBackdropFilter = '';
  }
}

function navPillEnsureLoop() {
  if (!_navSpringRaf) {
    _navSpringLastTs = performance.now();
    _navSpringRaf = requestAnimationFrame(navPillSpringStep);
  }
}

function navPillSpringStep(now) {
  _navSpringRaf = 0;
  const pill = $('navPill');
  if (!pill) return;
  const dt = Math.min(0.032, Math.max(0.004, (now - _navSpringLastTs) / 1000));
  _navSpringLastTs = now;

  const isMd4 = document.documentElement.dataset.uiStyle === 'md4';
  const stiffness = isMd4 ? 390 : 300;
  const damping   = isMd4 ? 26  : 17;

  const force = (_navSpringTarget - _navSpringPos) * stiffness;
  _navSpringVel += (force - _navSpringVel * damping) * dt;
  _navSpringPos += _navSpringVel * dt;

  /* 独立缩放弹簧：按住瞬间鼓起放大，松手 Q 弹回落 */
  const sStiff = isMd4 ? 420 : 350;
  const sDamp  = isMd4 ? 26  : 18;
  const sForce = (_navScaleTarget - _navScale) * sStiff;
  _navScaleVel += (sForce - _navScaleVel * sDamp) * dt;
  _navScale    += _navScaleVel * dt;

  const speed  = Math.abs(_navSpringVel);
  const dist   = Math.abs(_navSpringTarget - _navSpringPos);
  const sDist  = Math.abs(_navScaleTarget - _navScale);
  const sSpeed = Math.abs(_navScaleVel);

  if (dist < 0.0012 && speed < 0.008 && sDist < 0.0015 && sSpeed < 0.01) {
    _navSpringPos = _navSpringTarget;
    _navSpringVel = 0;
    _navScale = _navScaleTarget;
    _navScaleVel = 0;
    pill.classList.remove('moving');
    if (_navScaleTarget === 1) {
      pill.classList.remove('pressing', 'dragging');
      navPillSetLensActive(false);
    }
    navPillApplyTransform(_navSpringPos, _navScale, _navScale);
    return;
  }

  /* 速度耦合果冻拉伸叠加在当前缩放基底上 */
  const maxStretch = isMd4 ? 0.10 : 0.24;
  const stretch = Math.min(maxStretch, speed * (isMd4 ? 0.010 : 0.022));
  const sx = _navScale * (1 + stretch);
  const sy = _navScale / (1 + stretch * 0.52);
  const moving = speed > 0.35 || dist > 0.06;
  pill.classList.toggle('moving', moving);
  navPillSetLensActive(moving || _navScaleTarget > 1.01 || pill.classList.contains('pressing'));
  navPillApplyTransform(_navSpringPos, sx, sy);
  _navSpringRaf = requestAnimationFrame(navPillSpringStep);
}

function navPillSpringTo(targetIdx, releaseVel) {
  const pill = $('navPill');
  if (!pill) return;
  pill.classList.remove('pressing', 'dragging');
  _navScaleTarget = 1;
  const prevTarget = _navSpringTarget;
  _navSpringTarget = Number(targetIdx) || 0;
  if (typeof releaseVel === 'number' && Number.isFinite(releaseVel)) {
    _navSpringVel = Math.max(-18, Math.min(18, releaseVel));
  } else if (prevTarget !== _navSpringTarget) {
    /* 点击切换时注入轻微起步冲量，单格点按也能感受到清脆水滴回弹 */
    const dir = Math.sign(_navSpringTarget - _navSpringPos);
    if (dir !== 0) _navSpringVel += dir * 1.5;
  }
  navPillEnsureLoop();
}

(function initNavDrag() {
  const bar = $('mdNavbar');
  const pill = $('navPill');
  if (!bar || !pill) return;
  const items = Array.from(bar.querySelectorAll('.md-nav-item'));
  let activePtr = null;
  let startX = 0;
  let basePos = 0;
  let slotW = 0;
  let isDragging = false;
  let hoverIdx = 0;
  let lastMoveX = 0;
  let lastMoveTs = 0;

  window.addEventListener('resize', () => { _navLensReady = false; });

  bar.addEventListener('pointerdown', (e) => {
    if (e.button !== undefined && e.button !== 0 && e.pointerType === 'mouse') return;
    activePtr = e.pointerId;
    startX = e.clientX;
    lastMoveX = e.clientX;
    lastMoveTs = performance.now();
    _navLastDragVel = 0;
    isDragging = false;
    const rect = bar.getBoundingClientRect();
    slotW = Math.max(1, (rect.width - 10) / items.length);
    const curIdx = Math.max(0, items.findIndex(el => el.classList.contains('active')));
    basePos = _navSpringRaf ? _navSpringPos : curIdx;
    hoverIdx = curIdx;

    /* 按住瞬间放大并启用无色透明光学折射透镜（SukiSU Nova 风格） */
    const isMd4 = document.documentElement.dataset.uiStyle === 'md4';
    pill.classList.add('pressing');
    navPillSetLensActive(true);
    _navSpringTarget = curIdx;
    _navScaleTarget = isMd4 ? 1.07 : 1.34;
    _navScaleVel += isMd4 ? 0.8 : 2.6;
    navPillEnsureLoop();

    try { bar.setPointerCapture(e.pointerId); } catch (_) {}
  });

  bar.addEventListener('pointermove', (e) => {
    if (activePtr === null || e.pointerId !== activePtr) return;
    const dx = e.clientX - startX;
    if (!isDragging && Math.abs(dx) > 6) {
      isDragging = true;
      if (_navSpringRaf) { cancelAnimationFrame(_navSpringRaf); _navSpringRaf = 0; }
      pill.classList.remove('moving');
      pill.classList.add('pressing', 'dragging');
      navPillSetLensActive(true);
      _navScale = document.documentElement.dataset.uiStyle === 'md4' ? 1.07 : 1.34;
      _navScaleTarget = _navScale;
      _navScaleVel = 0;
    }
    if (!isDragging) return;

    const now = performance.now();
    const dt = Math.max(0.004, (now - lastMoveTs) / 1000);
    const instVel = ((e.clientX - lastMoveX) / slotW) / dt;
    _navLastDragVel = _navLastDragVel * 0.55 + instVel * 0.45;
    lastMoveX = e.clientX;
    lastMoveTs = now;

    const maxIdx = items.length - 1;
    const rawPos = basePos + dx / slotW;
    let drawPos = rawPos;
    let edgeStretch = 0;
    /* 边缘橡皮筋渐进阻尼：拉出最左/最右时水滴自然拉伸，松手弹回 */
    if (rawPos < 0) {
      const over = -rawPos;
      const damp = over / (1 + over * 2.4);
      drawPos = -damp * 0.35;
      edgeStretch = Math.min(0.22, damp * 0.36);
    } else if (rawPos > maxIdx) {
      const over = rawPos - maxIdx;
      const damp = over / (1 + over * 2.4);
      drawPos = maxIdx + damp * 0.35;
      edgeStretch = Math.min(0.22, damp * 0.36);
    }

    _navSpringPos = drawPos;
    const dragStretch = Math.min(0.14, Math.abs(_navLastDragVel) * 0.012);
    const sx = _navScale * (1 + dragStretch + edgeStretch);
    const sy = _navScale / (1 + (dragStretch + edgeStretch) * 0.48);
    navPillApplyTransform(drawPos, sx, sy);

    const nextIdx = Math.max(0, Math.min(maxIdx, Math.round(rawPos)));
    if (nextIdx !== hoverIdx) {
      hoverIdx = nextIdx;
      items.forEach((el, i) => el.classList.toggle('active', i === hoverIdx));
    }
  });

  function finishDrag(e) {
    if (activePtr === null || e.pointerId !== activePtr) return;
    activePtr = null;
    try { bar.releasePointerCapture(e.pointerId); } catch (_) {}
    if (!isDragging) {
      /* 纯按住未拖动：松手回弹收紧至原大小 */
      pill.classList.remove('pressing', 'dragging');
      _navScaleTarget = 1;
      navPillEnsureLoop();
      return;
    }
    isDragging = false;
    _navSuppressClick = true;
    setTimeout(() => { _navSuppressClick = false; }, 80);
    const targetBtn = items[hoverIdx];
    if (targetBtn) {
      switchPane(targetBtn.dataset.pane, targetBtn, true);
    } else {
      navPillSpringTo(hoverIdx, _navLastDragVel);
    }
    _navLastDragVel = 0;
  }

  bar.addEventListener('pointerup', finishDrag);
  bar.addEventListener('pointercancel', finishDrag);
})();

function isFittingSupported() {
  return hasRealFittingModel(cfg) || hasRealFittingModel(factoryCfg) || tele.has_target_conf === '1';
}

function updateFittingAvailability() {
  const ok = isFittingSupported();
  const navBtn = document.querySelector('.md-nav-item[data-pane="paneFitting"]');
  if (navBtn) {
    navBtn.classList.toggle('nav-disabled', !ok);
    navBtn.setAttribute('aria-disabled', ok ? 'false' : 'true');
  }
  const pane = $('paneFitting');
  if (pane) pane.classList.toggle('fitting-disabled', !ok);
  const sl = $('fittingOffsetSlider');
  if (sl) sl.disabled = !ok;
  if (!ok && pane && pane.classList.contains('active')) {
    const thrBtn = document.querySelector('.md-nav-item[data-pane="paneThresholds"]');
    if (thrBtn) switchPane('paneThresholds', thrBtn);
  }
}

let _fittingDirty = false;

function renderAll() {
  if (!cfg || !cfg.thermal_status_model) return;
  updateFittingAvailability();
  renderThresholdsTable();
  renderHalAndReport();
  if ($('paneFitting').classList.contains('active')) {
    _fittingDirty = false;
    renderFittingModels();
  } else {
    _fittingDirty = true;
  }
  if ($('paneSystem').classList.contains('active')) {
  }
  validateConfig();
}

/* ==================== 分区 1: 动态档位表格渲染与增删交互 ==================== */
function getFactoryModel() {
  const fm = factoryCfg?.thermal_status_model;
  return {
    up: Array.isArray(fm?.temp_threshold) && fm.temp_threshold.length >= 2 ? fm.temp_threshold : FACTORY_UP,
    dn: Array.isArray(fm?.temp_threshold_down) && fm.temp_threshold_down.length >= 2 ? fm.temp_threshold_down : FACTORY_DOWN,
    st: Array.isArray(fm?.thermal_status) && fm.thermal_status.length >= 2 ? fm.thermal_status : FACTORY_UP.map((_, i) => i - 1),
    rep: Array.isArray(fm?.thermal_status_report) ? fm.thermal_status_report : [0, 3, 6]
  };
}

function normalizeThermalStatusArray() {
  const tm = cfg?.thermal_status_model;
  if (!tm) return;
  const fm = getFactoryModel();
  const startLvl = (fm.st[0] !== undefined) ? fm.st[0] : -1;
  const n = (tm.temp_threshold || []).length;
  tm.thermal_status = Array.from({ length: n }, (_, idx) => startLvl + idx);
  const validSet = new Set(tm.thermal_status);
  tm.thermal_status_report = (tm.thermal_status_report || [])
    .filter(lvl => validSet.has(lvl))
    .sort((a, b) => a - b);
}

let _modalRowIdx = null;

function ensureHalStatusTrip() {
  if (!cfg.thermal_hal_status_trip) {
    const fh = factoryCfg?.thermal_hal_status_trip;
    cfg.thermal_hal_status_trip = {
      thermal_decs: Array.isArray(fh?.thermal_decs) ? [...fh.thermal_decs] : ['NONE', 'LIGHT', 'MODERATE', 'SEVERE', 'CRITICAL', 'EMERGENCY', 'SHUTDOWN'],
      thermal_status: Array.isArray(fh?.thermal_status) ? [...fh.thermal_status] : [...FACTORY_HAL]
    };
  }
}

function renderThresholdsTable() {
  const tm = cfg.thermal_status_model;
  const up = tm.temp_threshold || [];
  const dn = tm.temp_threshold_down || [];
  const st = tm.thermal_status || [];
  const rep = tm.thermal_status_report || [];
  const curLvl = computeLiveThermalLevel(true);
  const fm = getFactoryModel();

  ensureHalStatusTrip();
  updateLiveHalDom(curLvl);
  const halSt = cfg.thermal_hal_status_trip.thermal_status || [];
  const halDecs = cfg.thermal_hal_status_trip.thermal_decs || [];

  const firstLv = st.length > 0 ? st[0] : -1;
  const lastLv  = st.length > 0 ? st[st.length - 1] : (up.length - 2);
  const badge = $('lvlCountBadge');
  if (badge) {
    badge.textContent = `共 ${up.length} 档 (Lv.${firstLv}~${lastLv})`;
  }

  const repSum = $('activeReportSummary');
  if (repSum) {
    repSum.textContent = rep.length > 0 ? rep.map(r => 'Lv.' + r).join(', ') : '无 (已关闭全部广播上报)';
  }

  syncOffsetSliderDisplay();

  const rowsHtml = up.map((uVal, i) => {
    const dVal = dn[i] !== undefined ? dn[i] : (uVal - 2);
    const lvl = st[i] !== undefined ? st[i] : (i - 1);
    const isRep = rep.includes(lvl);
    const isCur = curLvl !== null && !isNaN(curLvl) && curLvl === lvl;

    const mappedHals = [];
    halSt.forEach((hLv, hIdx) => {
      if (hLv === lvl && halDecs[hIdx]) mappedHals.push(halDecs[hIdx]);
    });

    const baseU = fm.up[i] !== undefined ? fm.up[i] : uVal;
    const baseD = fm.dn[i] !== undefined ? fm.dn[i] : dVal;
    const diffU = uVal - baseU;
    const diffStr = diffU > 0 ? `+${diffU}°` : diffU < 0 ? `${diffU}°` : '';

    const rowErr = (i > 0 && (uVal <= up[i - 1] || dVal <= dn[i - 1])) || (dVal >= uVal);

    return `
      <div class="lvl-row ${isCur ? 'active-lvl' : ''} ${isRep ? 'report-lvl' : ''} ${rowErr ? 'err-lvl' : ''}" data-row-lvl="${lvl}">
        <div class="lvl-info">
          <div class="lvl-num">
            <span>Lv.${lvl}</span>
            <span class="rep-toggle ${isRep ? 'on' : ''}" onclick="toggleReportLevel(${lvl})" title="点击切换该档位是否向系统广播上报">${isRep ? '上报' : '不报'}</span>
          </div>
          <div class="lvl-tags">
            <span class="tag-pill badge-tonal" data-cur-pill="1" style="display:${isCur ? 'inline-flex' : 'none'}">当前</span>
            ${mappedHals.map(h => `<span class="tag-pill badge-warn" style="cursor:pointer" onclick="openLevelMoreModal(${i})" title="点击查看或修改 HAL 映射">${h}</span>`).join('')}
            ${diffStr ? `<span class="tag-pill badge-tonal">${diffStr}</span>` : ''}
          </div>
        </div>

        <div class="stepper ${uVal !== baseU ? 'changed' : ''}">
          <button class="step-btn" onclick="stepThreshold('up', ${i}, -1)">-</button>
          <input type="number" class="step-in" value="${uVal}" onchange="onThresholdInput('up', ${i}, this.value)">
          <button class="step-btn" onclick="stepThreshold('up', ${i}, 1)">+</button>
        </div>

        <div class="stepper ${dVal !== baseD ? 'changed' : ''}">
          <button class="step-btn" onclick="stepThreshold('down', ${i}, -1)">-</button>
          <input type="number" class="step-in" value="${dVal}" onchange="onThresholdInput('down', ${i}, this.value)">
          <button class="step-btn" onclick="stepThreshold('down', ${i}, 1)">+</button>
        </div>

        <div style="display:flex;justify-content:flex-end">
          <button class="more-dots-btn" onclick="openLevelMoreModal(${i})" title="更多档位与映射设置">
            <svg viewBox="0 0 24 24"><path d="M12 8c1.1 0 2-.9 2-2s-.9-2-2-2-2 .9-2 2 .9 2 2 2zm0 2c-1.1 0-2 .9-2 2s.9 2 2 2 2-.9 2-2-.9-2-2-2zm0 6c-1.1 0-2 .9-2 2s.9 2 2 2 2-.9 2-2-.9-2-2-2z"/></svg>
          </button>
        </div>
      </div>
    `;
  }).join('');

  $('lvlList').innerHTML = rowsHtml;
  updateLiveLevelDom(false);
  if ($('levelMoreModal').classList.contains('open') && _modalRowIdx !== null) {
    renderLevelMoreModal();
  }
}

function openLevelMoreModal(idx) {
  _modalRowIdx = idx;
  renderLevelMoreModal();
  $('levelMoreModal').classList.add('open');
}

function closeLevelMoreModal() {
  $('levelMoreModal').classList.remove('open');
  _modalRowIdx = null;
}

function renderLevelMoreModal() {
  if (!cfg || !cfg.thermal_status_model || _modalRowIdx === null) return;
  const tm = cfg.thermal_status_model;
  const up = tm.temp_threshold || [];
  const dn = tm.temp_threshold_down || [];
  const st = tm.thermal_status || [];
  const rep = tm.thermal_status_report || [];
  if (_modalRowIdx < 0 || _modalRowIdx >= up.length) {
    closeLevelMoreModal();
    return;
  }
  const idx = _modalRowIdx;
  const uVal = up[idx];
  const dVal = dn[idx] !== undefined ? dn[idx] : (uVal - 2);
  const lvl  = st[idx] !== undefined ? st[idx] : (idx - 1);
  const isRep = rep.includes(lvl);
  const curHyst = uVal - dVal;

  $('modalLvlTitle').textContent = `档位 Lv.${lvl} 更多设置`;
  $('modalLvlSub').textContent = `升温触发: ${uVal}°C · 降温回落: ${dVal}°C · 阈值差: ${curHyst}°C`;

  const hystIn = $('modalInHyst');
  if (hystIn) hystIn.value = curHyst;

  const repBtn = $('modalBtnReport');
  if (repBtn) {
    repBtn.textContent = isRep ? '广播上报: 已开启' : '广播上报: 未开启';
    repBtn.classList.toggle('tonal-primary', isRep);
  }

  ensureHalStatusTrip();
  const halDecs = cfg.thermal_hal_status_trip.thermal_decs || [];
  const halSt   = cfg.thermal_hal_status_trip.thermal_status || [];

  $('modalHalList').innerHTML = halDecs.map((hName, hIdx) => {
    const curMappedLvl = halSt[hIdx];
    const mappedIdx = st.indexOf(curMappedLvl);
    const curTempStr = (mappedIdx >= 0 && up[mappedIdx] !== undefined)
      ? `Lv.${curMappedLvl} (${up[mappedIdx]}°C)`
      : `Lv.${curMappedLvl} (末档外)`;
    const isHere = curMappedLvl === lvl;

    return `
      <div class="modal-hal-item ${isHere ? 'mapped-here' : ''}" onclick="assignHalToLevel(${hIdx}, ${lvl})">
        <div>
          <div class="modal-hal-name">
            <span>${hName}</span>
            <span class="tag-pill ${isHere ? 'badge-tonal' : 'badge-warn'}">${isHere ? '当前绑定此档' : '当前: ' + curTempStr}</span>
          </div>
          <div class="modal-hal-desc">${HAL_MEANINGS[hName] || ''}</div>
        </div>
        <span style="font-size:12px;font-weight:700;flex-shrink:0">${isHere ? '取消绑定' : '设为 Lv.' + lvl}</span>
      </div>
    `;
  }).join('');
}

function modalStepLevelHyst(delta) {
  if (_modalRowIdx === null || !cfg || !cfg.thermal_status_model) return;
  const tm = cfg.thermal_status_model;
  const curHyst = (tm.temp_threshold[_modalRowIdx] || 0) - (tm.temp_threshold_down[_modalRowIdx] || 0);
  modalSetLevelHyst(curHyst + delta);
}

function modalSetLevelHyst(rawVal) {
  if (_modalRowIdx === null || !cfg || !cfg.thermal_status_model) return;
  let gap = parseInt(rawVal, 10);
  if (isNaN(gap)) return;
  if (gap < 1) gap = 1;
  if (gap > 15) gap = 15;
  const tm = cfg.thermal_status_model;
  const uVal = tm.temp_threshold[_modalRowIdx];
  tm.temp_threshold_down[_modalRowIdx] = uVal - gap;
  dirty = true;
  renderThresholdsTable();
  validateConfig();
}

function modalInsertBefore() {
  if (_modalRowIdx === null) return;
  if (_modalRowIdx === 0) {
    addLevelAtStart();
  } else {
    insertLevelAfter(_modalRowIdx - 1);
  }
  closeLevelMoreModal();
}

function modalInsertAfter() {
  if (_modalRowIdx === null) return;
  insertLevelAfter(_modalRowIdx);
  closeLevelMoreModal();
}

function modalDeleteCurrent() {
  if (_modalRowIdx === null) return;
  const idx = _modalRowIdx;
  closeLevelMoreModal();
  removeLevelAt(idx);
}

function modalToggleReport() {
  if (_modalRowIdx === null || !cfg || !cfg.thermal_status_model) return;
  const st = cfg.thermal_status_model.thermal_status || [];
  const lvl = st[_modalRowIdx] !== undefined ? st[_modalRowIdx] : (_modalRowIdx - 1);
  toggleReportLevel(lvl);
}

function assignHalToLevel(halIdx, lvl) {
  ensureHalStatusTrip();
  const decs = cfg.thermal_hal_status_trip.thermal_decs || [];
  const hst  = cfg.thermal_hal_status_trip.thermal_status || [];
  const st   = cfg.thermal_status_model.thermal_status || [];
  const up   = cfg.thermal_status_model.temp_threshold || [];
  const lastLv = st.length > 0 ? st[st.length - 1] : 19;
  const hName = decs[halIdx] || ('HAL#' + halIdx);

  if (hst[halIdx] === lvl) {
    hst[halIdx] = lastLv + 1;
    toast(`已将 ${hName} 移至末档之外 (Lv.${lastLv + 1})`);
  } else {
    hst[halIdx] = lvl;
    const lvIdx = st.indexOf(lvl);
    const tStr = (lvIdx >= 0 && up[lvIdx] !== undefined) ? `${up[lvIdx]}°C` : '';
    toast(`已将 ${hName} (${HAL_MEANINGS[hName] || ''}) 映射至 Lv.${lvl} ${tStr}`);
  }
  dirty = true;
  renderThresholdsTable();
  validateConfig();
}

function updateOffsetGuide(guideId, slider, labels) {
  const guide = $(guideId);
  if (!guide || !slider) return;
  const rawPos = parseFloat(slider.value) || 0;
  const maxAbs = Math.max(Math.abs(parseFloat(slider.min) || 0), Math.abs(parseFloat(slider.max) || 1), 1);
  const pct = Math.max(-50, Math.min(50, (rawPos / maxAbs) * 50));
  const relaxDir = guide.dataset.relaxDir === 'left' ? 'left' : 'right';

  let state = 'neutral';
  if (Math.abs(rawPos) >= 0.001) {
    const isRelax = (relaxDir === 'right' && rawPos > 0) || (relaxDir === 'left' && rawPos < 0);
    state = isRelax ? 'relax' : 'cool';
  }
  guide.dataset.state = state;

  const fill = guide.querySelector('.offset-guide-fill');
  if (fill) {
    if (pct > 0) {
      fill.style.left = '50%';
      fill.style.width = `${pct.toFixed(1)}%`;
    } else if (pct < 0) {
      fill.style.left = `${(50 + pct).toFixed(1)}%`;
      fill.style.width = `${(-pct).toFixed(1)}%`;
    } else {
      fill.style.left = '50%';
      fill.style.width = '0%';
    }
  }

  const leftEl = guide.querySelector('.offset-guide-left');
  const rightEl = guide.querySelector('.offset-guide-right');
  if (leftEl) leftEl.classList.toggle('is-active', rawPos < -0.001);
  if (rightEl) rightEl.classList.toggle('is-active', rawPos > 0.001);

  const stateEl = guide.querySelector('.offset-guide-state');
  if (stateEl) {
    if (state === 'relax') stateEl.textContent = labels.relax;
    else if (state === 'cool') stateEl.textContent = labels.cool;
    else stateEl.textContent = labels.neutral || '原厂默认';
  }
}

function syncOffsetSliderDisplay() {
  const slider = $('offsetSlider');
  const lbl = $('offsetValLabel');
  if (!slider || !lbl || !cfg || !cfg.thermal_status_model) return;
  const up = cfg.thermal_status_model.temp_threshold || [];
  const fm = getFactoryModel();
  if (up.length === 0 || fm.up.length === 0) return;

  const cmpLen = Math.min(up.length, fm.up.length);
  let sumDiff = 0;
  let uniform = true;
  const firstDiff = up[0] - fm.up[0];
  for (let i = 0; i < cmpLen; i++) {
    const d = up[i] - fm.up[i];
    sumDiff += d;
    if (d !== firstDiff) uniform = false;
  }
  const avgDiff = Math.round(sumDiff / cmpLen);
  const clamped = Math.max(-10, Math.min(20, avgDiff));
  slider.value = String(clamped <= 0 ? clamped * 2 : clamped);

  const signStr = avgDiff > 0 ? `+${avgDiff}°C` : `${avgDiff}°C`;
  if (uniform && up.length === fm.up.length) {
    lbl.textContent = avgDiff === 0 ? '0°C (原厂默认)' : `${signStr} 偏移`;
  } else {
    lbl.textContent = `约 ${signStr} (含自定义微调)`;
  }
  updateOffsetGuide('offsetGuide', slider, {
    cool: '当前：更凉爽',
    relax: '当前：放宽温控',
    neutral: '原厂默认'
  });
  syncHalOffsetSliderDisplay();
}

function getFactoryHalTrip() {
  const fh = factoryCfg?.thermal_hal_status_trip?.thermal_status;
  return (Array.isArray(fh) && fh.length >= 7) ? fh : FACTORY_HAL;
}

function syncHalOffsetSliderDisplay() {
  const slider = $('halOffsetSlider');
  const lbl = $('halOffsetValLabel');
  const prev = $('halOffsetPreview');
  if (!slider || !lbl || !cfg) return;
  ensureHalStatusTrip();
  const cur = cfg.thermal_hal_status_trip.thermal_status || [];
  const fh = getFactoryHalTrip();
  if (cur.length < 5) return;

  if (prev) prev.textContent = `L${cur[1]}·M${cur[2]}·S${cur[3]}`;

  /* 以 LIGHT / MODERATE / SEVERE (索引 1..3) 相对原厂基准的平均偏移作为滑条回显 */
  let sumDiff = 0;
  let uniform = true;
  const d0 = cur[1] - fh[1];
  for (let i = 1; i <= 3; i++) {
    const d = cur[i] - fh[i];
    sumDiff += d;
    if (d !== d0) uniform = false;
  }
  const avgDiff = Math.round(sumDiff / 3);
  const clamped = Math.max(-3, Math.min(6, avgDiff));
  slider.value = String(clamped <= 0 ? clamped * 2 : clamped);

  const signStr = avgDiff > 0 ? `+${avgDiff}档` : `${avgDiff}档`;
  if (uniform && cur[0] - fh[0] === d0 && cur[4] - fh[4] === d0) {
    lbl.textContent = avgDiff === 0 ? '0档 (默认)' : `${signStr}`;
  } else {
    lbl.textContent = `约 ${signStr}`;
  }
  updateOffsetGuide('halOffsetGuide', slider, {
    cool: '当前：提前上报',
    relax: '当前：延后上报',
    neutral: '原厂默认'
  });
}

function onHalOffsetSliderChange(rawVal) {
  if (!cfg || !cfg.thermal_status_model) return;
  ensureHalStatusTrip();
  const rawPos = parseInt(rawVal, 10) || 0;
  /* 防呆非对称映射：左半 -6..0 映射 -3..0 档，右半 0..+6 映射 0..+6 档 */
  const offset = rawPos <= 0 ? Math.round(rawPos / 2) : rawPos;
  const fh = getFactoryHalTrip();
  const st = cfg.thermal_status_model.thermal_status || [];
  const minLvl = st.length ? Math.min(...st) : 0;
  const maxLvl = st.length ? Math.max(...st) : 20;

  /* 锁定 EMERGENCY(5) 与 SHUTDOWN(6) 不随滑条后移，守住过热关机红线 */
  const lockedEmerg = fh[5] !== undefined ? fh[5] : 15;
  const lockedShut = fh[6] !== undefined ? fh[6] : 20;
  const safeCeil = Math.min(maxLvl, lockedEmerg - 1);

  const next = [...fh];
  for (let i = 0; i <= 4; i++) {
    let v = fh[i] + offset;
    if (v < minLvl) v = minLvl;
    if (v > safeCeil) v = safeCeil;
    if (i > 0 && v < next[i - 1]) v = next[i - 1];
    next[i] = v;
  }
  next[5] = lockedEmerg;
  next[6] = lockedShut;

  cfg.thermal_hal_status_trip.thermal_status = next;
  dirty = true;
  renderThresholdsTable();
  validateConfig();
}

function onOffsetSliderChange(rawOffset, showToast = false) {
  if (!cfg || !cfg.thermal_status_model) return;
  const rawPos = parseInt(rawOffset, 10) || 0;
  const offset = rawPos <= 0 ? Math.round(rawPos / 2) : rawPos;
  const gap = parseInt($('inHystGap').value, 10) || 2;
  const fm = getFactoryModel();
  const tm = cfg.thermal_status_model;
  const curLen = tm.temp_threshold.length || fm.up.length;

  const newUp = [];
  const newDn = [];
  for (let i = 0; i < curLen; i++) {
    const baseU = (i < fm.up.length) ? fm.up[i] : (newUp[i - 1] - offset + 2);
    const baseD = (i < fm.dn.length) ? fm.dn[i] : (baseU - gap);
    const u = baseU + offset;
    const d = $('chkLockHyst').checked ? (u - gap) : (baseD + offset);
    newUp.push(u);
    newDn.push(d);
  }
  tm.temp_threshold = newUp;
  tm.temp_threshold_down = newDn;
  normalizeThermalStatusArray();
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  if (showToast) {
    toast(offset === 0 ? '已归零恢复原厂默认温度基准' : `已设置全局温控偏移 ${offset > 0 ? '+' + offset : offset}°C`);
  }
}

function stepThreshold(which, idx, delta) {
  const tm = cfg.thermal_status_model;
  const arr = which === 'up' ? tm.temp_threshold : tm.temp_threshold_down;
  onThresholdInput(which, idx, (arr[idx] || 0) + delta);
}

function onThresholdInput(which, idx, rawVal) {
  let v = parseInt(rawVal, 10);
  if (isNaN(v)) return;
  if (v < -20) v = -20;
  if (v > 120) v = 120;

  const tm = cfg.thermal_status_model;
  if (which === 'up') {
    tm.temp_threshold[idx] = v;
    if ($('chkLockHyst').checked) {
      const gap = parseInt($('inHystGap').value, 10) || 2;
      tm.temp_threshold_down[idx] = v - gap;
    }
  } else {
    tm.temp_threshold_down[idx] = v;
  }
  dirty = true;
  renderThresholdsTable();
  validateConfig();
}

function addLevelAtStart() {
  if (!cfg || !cfg.thermal_status_model) return;
  const tm = cfg.thermal_status_model;
  const gap = parseInt($('inHystGap').value, 10) || 2;
  const firstUp = tm.temp_threshold[0] !== undefined ? tm.temp_threshold[0] : 25;
  const firstDn = tm.temp_threshold_down[0] !== undefined ? tm.temp_threshold_down[0] : (firstUp - gap);
  const newUp = firstUp - 2;
  const newDn = $('chkLockHyst').checked ? (newUp - gap) : Math.min(newUp - 1, firstDn - 2);

  tm.temp_threshold.unshift(newUp);
  tm.temp_threshold_down.unshift(newDn);
  normalizeThermalStatusArray();
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  toast(`已在首部新增档位 (${newUp}°C / ${newDn}°C)，当前共 ${tm.temp_threshold.length} 档`);
}

function addLevelAtEnd() {
  if (!cfg || !cfg.thermal_status_model) return;
  const tm = cfg.thermal_status_model;
  const gap = parseInt($('inHystGap').value, 10) || 2;
  const len = tm.temp_threshold.length;
  const lastUp = len > 0 ? tm.temp_threshold[len - 1] : 63;
  const lastDn = len > 0 ? tm.temp_threshold_down[len - 1] : (lastUp - gap);
  const newUp = lastUp + 2;
  const newDn = $('chkLockHyst').checked ? (newUp - gap) : Math.min(newUp - 1, lastDn + 2);

  tm.temp_threshold.push(newUp);
  tm.temp_threshold_down.push(newDn);
  normalizeThermalStatusArray();
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  toast(`已在尾部新增档位 (${newUp}°C / ${newDn}°C)，当前共 ${tm.temp_threshold.length} 档`);
}

function insertLevelAfter(idx) {
  if (!cfg || !cfg.thermal_status_model) return;
  const tm = cfg.thermal_status_model;
  const up = tm.temp_threshold;
  const dn = tm.temp_threshold_down;
  if (idx >= up.length - 1) {
    addLevelAtEnd();
    return;
  }
  const gap = parseInt($('inHystGap').value, 10) || 2;
  const curUp = up[idx];
  const nextUp = up[idx + 1];
  const newUp = (nextUp - curUp >= 2) ? Math.floor((curUp + nextUp) / 2) : (curUp + 1);
  const newDn = $('chkLockHyst').checked ? (newUp - gap) : Math.min(newUp - 1, (dn[idx] ?? (curUp - gap)) + 1);

  up.splice(idx + 1, 0, newUp);
  dn.splice(idx + 1, 0, newDn);

  for (let k = idx + 2; k < up.length; k++) {
    if (up[k] <= up[k - 1]) up[k] = up[k - 1] + 1;
    if ($('chkLockHyst').checked) {
      dn[k] = up[k] - gap;
    } else {
      if (dn[k] <= dn[k - 1]) dn[k] = dn[k - 1] + 1;
      if (dn[k] >= up[k]) dn[k] = up[k] - 1;
    }
  }

  normalizeThermalStatusArray();
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  toast(`已在第 ${idx + 1} 档后插入新档位 (${newUp}°C)，当前共 ${up.length} 档`);
}

function removeLevelAt(idx) {
  if (!cfg || !cfg.thermal_status_model) return;
  const tm = cfg.thermal_status_model;
  if (tm.temp_threshold.length <= 2) {
    toast('Horae 温控状态机至少需要保留 2 个档位');
    return;
  }
  const removedUp = tm.temp_threshold[idx];
  tm.temp_threshold.splice(idx, 1);
  tm.temp_threshold_down.splice(idx, 1);
  normalizeThermalStatusArray();
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  toast(`已删除 ${removedUp}°C 档位，当前共 ${tm.temp_threshold.length} 档`);
}

function removeLastLevel() {
  if (!cfg || !cfg.thermal_status_model) return;
  const len = cfg.thermal_status_model.temp_threshold.length;
  removeLevelAt(len - 1);
}

function syncAllHyst() {
  if (!cfg || !cfg.thermal_status_model) return;
  const gap = parseInt($('inHystGap').value, 10) || 2;
  const tm = cfg.thermal_status_model;
  tm.temp_threshold_down = tm.temp_threshold.map(x => x - gap);
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  toast(`已将全部 ${tm.temp_threshold.length} 档降温回落对齐为 UP - ${gap}°C`);
}

function toggleReportLevel(lvl) {
  const tm = cfg.thermal_status_model;
  const rep = new Set(tm.thermal_status_report || []);
  if (rep.has(lvl)) rep.delete(lvl);
  else rep.add(lvl);
  tm.thermal_status_report = Array.from(rep).sort((a, b) => a - b);
  dirty = true;
  renderThresholdsTable();
  validateConfig();
}

function resetReportAndHal() {
  if (!cfg || !cfg.thermal_status_model) return;
  const fm = getFactoryModel();
  const validSet = new Set(cfg.thermal_status_model.thermal_status || []);
  cfg.thermal_status_model.thermal_status_report = fm.rep.filter(lvl => validSet.has(lvl));
  ensureHalStatusTrip();
  const fh = factoryCfg?.thermal_hal_status_trip?.thermal_status;
  cfg.thermal_hal_status_trip.thermal_status = Array.isArray(fh) ? [...fh] : [...FACTORY_HAL];
  _openHalLvl = null;
  dirty = true;
  renderThresholdsTable();
  validateConfig();
  toast('已恢复原厂广播上报节点与 HAL 严重度映射');
}

/* ==================== 全局容错与大数据参数同步 ==================== */
function renderHalAndReport() {
  $('inMaxAbn').value = cfg.max_abn_tz_detect_times !== undefined ? cfg.max_abn_tz_detect_times : 60;
  $('chkBigData').checked = !!(cfg.big_data && cfg.big_data.enable === 1);
}

async function onGlobalParamChange() {
  if (!cfg) return;
  const abn = parseInt($('inMaxAbn').value, 10);
  if (!isNaN(abn) && abn > 0) cfg.max_abn_tz_detect_times = abn;
  if (!cfg.big_data) cfg.big_data = {};
  cfg.big_data.enable = $('chkBigData').checked ? 1 : 0;
  try {
    if (!factoryCfg) await buildTrueFactoryConfig();
    let baseCfg = null;
    try {
      const r = await sh('dump');
      if (r.ok && r.txt.trim()) baseCfg = JSON.parse(r.txt);
    } catch (_) {}
    if (!baseCfg) baseCfg = JSON.parse(JSON.stringify(factoryCfg));
    if (cfg.max_abn_tz_detect_times !== undefined) {
      baseCfg.max_abn_tz_detect_times = cfg.max_abn_tz_detect_times;
    }
    if (cfg.big_data !== undefined) {
      baseCfg.big_data = JSON.parse(JSON.stringify(cfg.big_data));
    }
    const jsonStr = JSON.stringify(baseCfg);
    const b64 = btoa(unescape(encodeURIComponent(jsonStr)));
    const wRes = await raw('echo ' + q(b64) + ' | base64 -d > ' + W + '/pending.json && echo WRITE_OK');
    if (wRes.ok && wRes.txt.includes('WRITE_OK')) {
      const aRes = await sh('apply', W + '/pending.json');
      if (aRes.ok && !aRes.txt.includes('ERROR:')) {
        try { localStorage.setItem('horae_last_saved_json', jsonStr); } catch (_) {}
        toast('传感器/统计参数已立即生效');
        return;
      }
    }
    toast('参数保存失败，请检查日志');
  } catch (e) {
    toast('参数生效异常: ' + (e?.message || e));
  }
}

/* ==================== 分区 3: 壳温拟合模型精细调校 ==================== */
function renderFittingModels() {
  const models = cfg?.shell_temp_fitting_model?.default?.temp_model;
  if (!models) {
    $('fittingSubtabs').innerHTML = '';
    $('fittingEditor').innerHTML = '<div style="color:var(--md-error)">缺少 shell_temp_fitting_model 数据</div>';
    return;
  }
  const keys = Object.keys(models);
  if (!keys.includes(activeFittingZone)) activeFittingZone = keys[0];

  $('fittingSubtabs').innerHTML = keys.map(k =>
    `<div class="seg-item ${k === activeFittingZone ? 'active' : ''}" onclick="selectFittingZone('${k}')">${k}</div>`
  ).join('');

  const m = models[activeFittingZone];
  const zones = m.thermal_zone || [];
  const hasC1 = Array.isArray(m.coefficient_1);
  const hasC2 = Array.isArray(m.coefficient_2);
  const hasC3 = Array.isArray(m.coefficient_3);

  let html = `
    <div class="ctrl-row" style="border-top:none;padding-top:2px">
      <span>部位参数 (index: ${m.index}, type: ${m.type})</span>
      <span class="badge-tonal">${zones.length} 路传感器</span>
    </div>
  `;

  if (m.const_coeff !== undefined) {
    const eqDeg = (m.const_coeff / 1000).toFixed(2);
    html += `
      <div class="ctrl-row">
        <span>常数偏置 <b>const_coeff</b> (≈ ${eqDeg}°C)</span>
        <div style="display:flex;align-items:center;gap:6px">
          <button class="sm" onclick="adjustZoneConst('${activeFittingZone}', -500)">-0.5°C</button>
          <input type="number" step="0.1" class="num-input" style="width:76px" value="${m.const_coeff}" onchange="setZoneConst('${activeFittingZone}', this.value)">
          <button class="sm" onclick="adjustZoneConst('${activeFittingZone}', 500)">+0.5°C</button>
        </div>
      </div>
    `;
  }

  if (m.bat_bias !== undefined) {
    html += `
      <div class="ctrl-row">
        <span>电池温差偏置 <b>bat_bias</b> (m°C)</span>
        <input type="number" class="num-input" style="width:76px" value="${m.bat_bias}" onchange="setZoneBatBias('${activeFittingZone}', this.value)">
      </div>
    `;
  }

  html += zones.map((zName, idx) => {
    const liveVal = _latestZoneMap[zName];
    return `
      <div class="tz-card">
        <div class="tz-card-hdr">
          <span class="tz-card-name">${idx + 1}. ${zName}</span>
          <span class="tz-card-live" data-tz-live="${zName}">${liveVal ? '实时 ' + liveVal : ''}</span>
        </div>
        <div class="tz-coeff-grid">
          <div class="tz-coeff-cell">
            <span class="tz-coeff-lbl">主权重 coeff</span>
            <input type="number" step="0.0001" class="coeff-in" value="${m.coefficient?.[idx] ?? 0}" onchange="setZoneCoeff('${activeFittingZone}', 'coefficient', ${idx}, this.value)">
          </div>
          ${hasC1 ? `
          <div class="tz-coeff-cell">
            <span class="tz-coeff-lbl">coeff_1</span>
            <input type="number" step="0.0001" class="coeff-in" value="${m.coefficient_1?.[idx] ?? 0}" onchange="setZoneCoeff('${activeFittingZone}', 'coefficient_1', ${idx}, this.value)">
          </div>` : ''}
          ${hasC2 ? `
          <div class="tz-coeff-cell">
            <span class="tz-coeff-lbl">coeff_2</span>
            <input type="number" step="0.0001" class="coeff-in" value="${m.coefficient_2?.[idx] ?? 0}" onchange="setZoneCoeff('${activeFittingZone}', 'coefficient_2', ${idx}, this.value)">
          </div>` : ''}
          ${hasC3 ? `
          <div class="tz-coeff-cell">
            <span class="tz-coeff-lbl">coeff_3</span>
            <input type="number" step="0.0001" class="coeff-in" value="${m.coefficient_3?.[idx] ?? 0}" onchange="setZoneCoeff('${activeFittingZone}', 'coefficient_3', ${idx}, this.value)">
          </div>` : ''}
        </div>
      </div>
    `;
  }).join('');

  $('fittingEditor').innerHTML = html;
  syncFittingOffsetSliderDisplay();
}

function toggleNtcZones() {
  const body = $('ntcZonesBody');
  const badge = $('ntcCollapseBadge');
  if (!body || !badge) return;
  const open = body.style.display === 'none';
  body.style.display = open ? 'block' : 'none';
  badge.textContent = open ? '收起 ▴' : '展开 ▾';
}

let _deployedConstCoeffAvg = null;

function getAvgConstCoeff(modelObj) {
  const tm = modelObj?.shell_temp_fitting_model?.default?.temp_model;
  if (!tm) return null;
  const vals = Object.values(tm)
    .map(m => m?.const_coeff)
    .filter(v => typeof v === 'number' && !isNaN(v));
  if (vals.length === 0) return null;
  return vals.reduce((a, b) => a + b, 0) / vals.length;
}

function syncFittingOffsetSliderDisplay() {
  const slider = $('fittingOffsetSlider');
  const lbl = $('fittingOffsetValLabel');
  const previewEl = $('fittingPreviewTemp');
  const models = cfg?.shell_temp_fitting_model?.default?.temp_model;
  const baseModels = factoryCfg?.shell_temp_fitting_model?.default?.temp_model;
  if (!slider || !lbl || !models || !baseModels) return;

  const diffs = [];
  Object.keys(models).forEach(k => {
    const m = models[k];
    const bm = baseModels[k];
    if (m && bm && typeof m.const_coeff === 'number' && typeof bm.const_coeff === 'number') {
      diffs.push((m.const_coeff - bm.const_coeff) / 1000);
    }
  });
  if (diffs.length === 0) return;

  const sum = diffs.reduce((a, b) => a + b, 0);
  const avgDiff = Math.round((sum / diffs.length) * 2) / 2;
  const uniform = diffs.every(d => Math.abs(d - diffs[0]) < 0.05);
  const clamped = Math.max(-20, Math.min(10, avgDiff));
  slider.value = String(clamped <= 0 ? clamped : Math.round(clamped * 2));

  const valText = Number.isInteger(avgDiff) ? String(avgDiff) : avgDiff.toFixed(1);
  const signStr = avgDiff > 0 ? `+${valText}°C` : `${valText}°C`;
  if (uniform && Math.abs(avgDiff) < 0.05) {
    lbl.textContent = '0°C (原厂默认)';
  } else if (uniform) {
    lbl.textContent = `${signStr} 偏移`;
  } else {
    lbl.textContent = `约 ${signStr} (含自定义微调)`;
  }
  updateOffsetGuide('fittingOffsetGuide', slider, {
    cool: '当前：抬高壳温',
    relax: '当前：压低壳温',
    neutral: '原厂默认'
  });

  if (previewEl) {
    const liveT = parseFloat(tele.temp_celsius);
    const curAvg = getAvgConstCoeff(cfg);
    const depAvg = (_deployedConstCoeffAvg !== null) ? _deployedConstCoeffAvg : getAvgConstCoeff(factoryCfg);
    if (!isNaN(liveT) && curAvg !== null && depAvg !== null) {
      const est = liveT + (curAvg - depAvg) / 1000;
      previewEl.textContent = `预计壳温 ${est.toFixed(1)} °C`;
      previewEl.style.color = est >= 45 ? 'var(--md-error)' : est >= 39 ? 'var(--md-warn)' : 'var(--md-primary)';
    } else {
      previewEl.textContent = '预计壳温 -- °C';
    }
  }
}

function onFittingOffsetSliderChange(rawOffset) {
  const models = cfg?.shell_temp_fitting_model?.default?.temp_model;
  const baseModels = factoryCfg?.shell_temp_fitting_model?.default?.temp_model;
  if (!models) return;
  const rawPos = parseFloat(rawOffset) || 0;
  const offsetDeg = rawPos <= 0 ? rawPos : Math.round((rawPos / 2) * 2) / 2;
  Object.keys(models).forEach(k => {
    const m = models[k];
    if (m && typeof m.const_coeff === 'number') {
      const baseConst = (baseModels && baseModels[k] && typeof baseModels[k].const_coeff === 'number')
        ? baseModels[k].const_coeff
        : m.const_coeff;
      m.const_coeff = Math.round(baseConst + offsetDeg * 1000);
    }
  });
  dirty = true;
  renderFittingModels();
  validateConfig();
}

function selectFittingZone(z) {
  activeFittingZone = z;
  renderFittingModels();
}

function adjustZoneConst(zone, delta) {
  const m = cfg.shell_temp_fitting_model.default.temp_model[zone];
  if (m && typeof m.const_coeff === 'number') {
    m.const_coeff = Math.round((m.const_coeff + delta) * 10) / 10;
    dirty = true;
    renderFittingModels();
    validateConfig();
  }
}

function setZoneConst(zone, val) {
  const v = parseFloat(val);
  if (isNaN(v)) return;
  cfg.shell_temp_fitting_model.default.temp_model[zone].const_coeff = v;
  dirty = true;
  renderFittingModels();
  validateConfig();
}

function setZoneBatBias(zone, val) {
  const v = parseInt(val, 10);
  if (isNaN(v)) return;
  cfg.shell_temp_fitting_model.default.temp_model[zone].bat_bias = v;
  dirty = true;
  validateConfig();
}

function setZoneCoeff(zone, arrKey, idx, val) {
  const v = parseFloat(val);
  if (isNaN(v)) return;
  cfg.shell_temp_fitting_model.default.temp_model[zone][arrKey][idx] = v;
  dirty = true;
  validateConfig();
}

async function loadLiveZones(silent = false) {
  if (_sensorLoading) return;
  _sensorLoading = true;
  const box = $('liveZonesBox');
  if (!silent && !Object.keys(_latestZoneMap).length) {
    box.innerHTML = '<span style="color:var(--md-on-surface-variant);font-size:12px">读取中...</span>';
  }
  try {
    const r = await sh('zones');
    if (!r.ok || !r.txt.trim()) {
      if (!silent) box.innerHTML = '<span style="color:var(--md-error)">读取失败</span>';
      return;
    }
    const interested = new Set(['ap_ntc', 'battery', 'ltepa_ntc', 'nrpa_ntc', 'master_cp_temp', 'quiet-pa-ntc', 'quiet-rf-bottom-ntc', 'soc_max', 'gpu_max']);
    const items = [];
    const zMap = {};
    r.txt.trim().split('\n').forEach(line => {
      const idx = line.indexOf('=');
      if (idx <= 0) return;
      const k = line.slice(0, idx).trim();
      const v = line.slice(idx + 1).trim();
      const num = parseInt(v, 10);
      if (!isNaN(num) && num <= -30000) return;
      const deg = !isNaN(num) ? (Math.abs(num) > 200 ? (num / 1000).toFixed(1) + '°C' : num + '°C') : v;
      zMap[k] = deg;
      if (interested.has(k) || k.includes('ntc') || k.includes('temp') || k.includes('therm')) {
        items.push({ k, deg, priority: interested.has(k) ? 0 : 1 });
      }
    });
    _latestZoneMap = zMap;
    items.sort((a, b) => a.priority - b.priority || a.k.localeCompare(b.k));
    const topItems = items.slice(0, 16);
    const keySig = topItems.map(it => it.k).join('|');

    const escAttr = s => String(s).replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
    if (keySig !== _renderedSensorKeys || !box.querySelector('[data-sensor-val]')) {
      _renderedSensorKeys = keySig;
      box.innerHTML = topItems.map(it => {
        const ek = escAttr(it.k);
        return `<div class="sensor-item"><span class="sensor-name" title="${ek}">${ek}</span><b class="sensor-val" data-sensor-val="${ek}">${escAttr(it.deg)}</b></div>`;
      }).join('') || '<span>未找到匹配的传感器</span>';
    } else {
      const valEls = box.querySelectorAll('[data-sensor-val]');
      const elMap = {};
      valEls.forEach(el => { elMap[el.getAttribute('data-sensor-val')] = el; });
      topItems.forEach(it => {
        const el = elMap[it.k];
        if (el && el.textContent !== it.deg) el.textContent = it.deg;
      });
    }

    document.querySelectorAll('[data-tz-live]').forEach(el => {
      const zName = el.getAttribute('data-tz-live');
      const nextTxt = zMap[zName] ? ('实时 ' + zMap[zName]) : '';
      if (el.textContent !== nextTxt) el.textContent = nextTxt;
    });
  } finally {
    _sensorLoading = false;
  }
}

/* ==================== 安全校验引擎 ==================== */
function validateConfig() {
  const pill = $('validationStatus');
  syncFabState();

  if (!cfg || !cfg.thermal_status_model) {
    pill.textContent = '配置未加载';
    pill.style.color = 'var(--md-error)';
    return false;
  }
  const tm = cfg.thermal_status_model;
  const up = tm.temp_threshold || [];
  const dn = tm.temp_threshold_down || [];
  const st = tm.thermal_status || [];
  const errs = [];

  if (up.length < 2) {
    errs.push(`温控档位数量至少需 2 档 (当前 ${up.length} 档)`);
  }
  if (up.length !== dn.length || up.length !== st.length) {
    errs.push(`阈值与状态数组长度不一致 (UP:${up.length} / DN:${dn.length} / ST:${st.length})`);
  }
  for (let i = 1; i < up.length; i++) {
    const lvName = st[i] !== undefined ? st[i] : (i - 1);
    if (up[i] <= up[i - 1]) {
      errs.push(`Lv.${lvName} 升温值 (${up[i]}°C) 需大于前一档 (${up[i - 1]}°C)`);
      break;
    }
  }
  for (let i = 1; i < dn.length; i++) {
    const lvName = st[i] !== undefined ? st[i] : (i - 1);
    if (dn[i] <= dn[i - 1]) {
      errs.push(`Lv.${lvName} 降温值 (${dn[i]}°C) 需大于前一档 (${dn[i - 1]}°C)`);
      break;
    }
  }
  for (let i = 0; i < up.length; i++) {
    const lvName = st[i] !== undefined ? st[i] : (i - 1);
    if (dn[i] >= up[i]) {
      errs.push(`Lv.${lvName} 降温值 (${dn[i]}°C) 需小于升温值 (${up[i]}°C)`);
      break;
    }
  }

  const isNewPlatform = hasRealFittingModel(factoryCfg) || tele.has_target_conf === '1';
  if (isNewPlatform && !hasRealFittingModel(cfg)) {
    errs.push('机型壳温拟合模型缺失，请点击 [载入原厂]');
  }

  if (errs.length > 0) {
    pill.textContent = errs[0];
    pill.style.color = 'var(--md-error)';
    return false;
  }

  const modeTag = isNewPlatform ? `${up.length} 档` : `${up.length} 档 · 旧平台兼容`;
  pill.textContent = dirty ? `校验通过 (${modeTag}) · 有未部署的修改` : `校验通过 (${modeTag}) · 策略已同步`;
  pill.style.color = dirty ? 'var(--md-warn)' : 'var(--md-primary)';
  return true;
}

/* ==================== 部署、回滚、服务与备份管理 ==================== */
async function deploySection(scope) {
  if (!validateConfig()) {
    toast('配置校验未通过，请先修正异常项', 3200);
    return;
  }
  const scopePanes = { thresholds: 'paneThresholds', fitting: 'paneFitting', system: 'paneSystem' };
  const scopeLabels = { thresholds: '温控阈值', fitting: '壳温拟合', system: '设置' };
  const paneId = scopePanes[scope] || getActivePaneId();
  const label = scopeLabels[scope] || '策略';
  if (!beginBgTask(paneId, `部署${label}中...`)) return;

  try {
    if (!factoryCfg) await buildTrueFactoryConfig();
    let baseCfg = null;
    try {
      const r = await sh('dump');
      if (r.ok && r.txt.trim()) baseCfg = JSON.parse(r.txt);
    } catch (_) {}
    if (!baseCfg) baseCfg = JSON.parse(JSON.stringify(factoryCfg));
    if (hasRealFittingModel(factoryCfg) && !hasRealFittingModel(baseCfg)) {
      baseCfg.shell_temp_fitting_model = JSON.parse(JSON.stringify(factoryCfg.shell_temp_fitting_model));
      if (factoryCfg.thermal_hal_status_trip && !baseCfg.thermal_hal_status_trip) {
        baseCfg.thermal_hal_status_trip = JSON.parse(JSON.stringify(factoryCfg.thermal_hal_status_trip));
      }
      if (factoryCfg.ambient_model_version && !baseCfg.ambient_model_version) {
        baseCfg.ambient_model_version = JSON.parse(JSON.stringify(factoryCfg.ambient_model_version));
      }
    }

    if (scope === 'thresholds') {
      baseCfg.thermal_status_model = JSON.parse(JSON.stringify(cfg.thermal_status_model));
      if (cfg.thermal_hal_status_trip) {
        baseCfg.thermal_hal_status_trip = JSON.parse(JSON.stringify(cfg.thermal_hal_status_trip));
      }
      thrSourceMode = 'current';
    } else if (scope === 'fitting') {
      baseCfg.shell_temp_fitting_model = JSON.parse(JSON.stringify(cfg.shell_temp_fitting_model));
      fitSourceMode = 'current';
      _deployedConstCoeffAvg = getAvgConstCoeff(cfg);
    } else if (scope === 'system') {
      if (cfg.max_abn_tz_detect_times !== undefined) {
        baseCfg.max_abn_tz_detect_times = cfg.max_abn_tz_detect_times;
      }
      if (cfg.big_data !== undefined) {
        baseCfg.big_data = JSON.parse(JSON.stringify(cfg.big_data));
      }
    }

    const jsonStr = JSON.stringify(baseCfg);
    const b64 = btoa(unescape(encodeURIComponent(jsonStr)));

    const wRes = await raw('echo ' + q(b64) + ' | base64 -d > ' + W + '/pending.json && echo WRITE_OK');
    if (!wRes.ok || !wRes.txt.includes('WRITE_OK')) {
      toast('写入临时配置失败');
      logOut(wRes.txt);
      return;
    }
    const aRes = await sh('apply', W + '/pending.json');
    logOut(aRes.txt);
    if (!aRes.ok || aRes.txt.includes('ERROR:')) {
      toast('部署失败，请检查终端日志', 3400);
      return;
    }
    try { localStorage.setItem('horae_last_saved_json', jsonStr); } catch (e) {}
    dirty = false;
    updateSourceIndicator();
    validateConfig();
    await refreshTelemetry();
    toast(`${label}已部署并热重载生效`);
  } catch (e) {
    toast(`${label}部署异常: ` + (e?.message || e), 3200);
  } finally {
    endBgTask(paneId);
  }
}

async function deployConfig() {
  if (!validateConfig()) {
    toast('配置校验未通过，请先修正异常项', 3200);
    return;
  }
  const jsonStr = JSON.stringify(cfg);
  const b64 = btoa(unescape(encodeURIComponent(jsonStr)));

  toast('正在加密并写入 /data/oplus_lib/horae.conf...');
  const wRes = await raw('echo ' + q(b64) + ' | base64 -d > ' + W + '/pending.json && echo WRITE_OK');
  if (!wRes.ok || !wRes.txt.includes('WRITE_OK')) {
    toast('写入临时配置失败');
    logOut(wRes.txt);
    return;
  }

  const aRes = await sh('apply', W + '/pending.json');
  logOut(aRes.txt);
  if (!aRes.ok || aRes.txt.includes('ERROR:')) {
    toast('部署失败，请检查终端日志', 3400);
    return;
  }

  try {
    localStorage.setItem('horae_last_saved_json', jsonStr);
  } catch (e) {}

  dirty = false;
  toast('部署成功，新温控策略已生效', 2800);
  await refreshTelemetry();
  await reloadSource('current');
}

let _lastSavedCandidate = null;

function buildConfigFingerprint(c) {
  if (!c || typeof c !== 'object') return '';
  return JSON.stringify({
    tm: c.thermal_status_model || null,
    hal: c.thermal_hal_status_trip || null,
    fit: c.shell_temp_fitting_model?.default?.temp_model || null,
    abn: c.max_abn_tz_detect_times ?? 60,
    bd: c.big_data?.enable ?? 1
  });
}

function summarizeConfigBrief(c) {
  const up = c?.thermal_status_model?.temp_threshold || [];
  const rep = c?.thermal_status_model?.thermal_status_report || [];
  const hal = c?.thermal_hal_status_trip?.thermal_status || [];
  const fc  = c?.shell_temp_fitting_model?.default?.temp_model?.front?.const_coeff;
  const rangeStr = up.length > 0 ? `${up.length} 档 (${up[0]}°C ~ ${up[up.length - 1]}°C)` : '未知';
  const repStr = rep.length > 0 ? rep.map(r => 'Lv.' + r).join(',') : '无';
  const halStr = hal.length > 0 ? hal.join(',') : '默认';
  const fcStr = fc !== undefined ? `${fc} (${(fc / 1000).toFixed(2)}°C)` : '-';
  return `档位: <b>${rangeStr}</b><br>上报: <b>${repStr}</b> · HAL: <b>[${halStr}]</b><br>front偏置: <b>${fcStr}</b>`;
}

async function checkSavedConfigDiff() {
  if (!cfg) return;
  let savedStr = '';
  try {
    const r = await sh('dump_saved');
    if (r.ok && r.txt && r.txt.trim().startsWith('{')) {
      savedStr = r.txt.trim();
    }
  } catch (e) {}
  if (!savedStr) {
    try {
      savedStr = localStorage.getItem('horae_last_saved_json') || '';
    } catch (e) {}
  }
  if (!savedStr || !savedStr.startsWith('{')) return;

  try {
    const savedObj = JSON.parse(savedStr);
    if (!savedObj || !savedObj.thermal_status_model) return;
    const curFp = buildConfigFingerprint(cfg);
    const savFp = buildConfigFingerprint(savedObj);
    if (curFp !== savFp) {
      _lastSavedCandidate = savedObj;
      $('syncDiffDetail').innerHTML = `
        <div style="margin-bottom:8px;padding-bottom:8px;border-bottom:1px solid var(--md-outline-variant)">
          <div style="color:var(--md-warn);font-weight:700;margin-bottom:2px">系统当前生效配置：</div>
          ${summarizeConfigBrief(cfg)}
        </div>
        <div>
          <div style="color:var(--md-primary);font-weight:700;margin-bottom:2px">上次保存的配置：</div>
          ${summarizeConfigBrief(savedObj)}
        </div>
      `;
      $('syncSavedModal').classList.add('open');
    }
  } catch (e) {
    console.warn('比对上次保存配置失败:', e);
  }
}

function closeSyncSavedModal() {
  $('syncSavedModal').classList.remove('open');
}

async function syncToLastSaved(deployNow) {
  if (!_lastSavedCandidate) {
    closeSyncSavedModal();
    return;
  }
  cfg = JSON.parse(JSON.stringify(_lastSavedCandidate));
  dirty = true;
  renderAll();
  closeSyncSavedModal();
  if (deployNow) {
    await deployConfig();
  } else {
    toast('已将上次保存的配置载入界面，点击右下角即可部署');
  }
}

async function hotReload() {
  const r = await sh('reload');
  logOut(r.txt);
  toast('已触发在线配置热重载');
  await refreshTelemetry();
}

async function rollbackFactory() {
  if (!(await uiConfirm('确认删除 /data/oplus_lib/horae.conf 覆盖层并恢复系统默认温控？', '恢复原厂温控'))) return;
  const r = await sh('rollback');
  logOut(r.txt);
  toast('已删除覆盖层并恢复原厂温控');
  dirty = false;
  await refreshTelemetry();
  await reloadSource('current');
}

async function ctrlService(act, val) {
  const r = await sh('service', act + (val !== undefined ? ' ' + val : ''));
  logOut(r.txt);
  toast(`已执行服务操作: ${act}`);
  await refreshTelemetry();
}

async function createGlobalBackup() {
  const r = await sh('backup_global');
  if (!r.ok || r.txt.includes('ERROR:')) {
    toast('创建全局备份失败');
    return;
  }
  toast('已创建全局备份快照');
  await loadBackups();
}

async function deleteBackup(name) {
  if (!(await uiConfirm(`确认删除备份 [${name}]？`, '删除备份'))) return;
  const r = await sh('del_backup', q(name));
  toast('已删除备份: ' + name);
  await loadBackups();
}

async function loadBackups() {
  const r = await sh('backups');
  const box = $('backupList');
  if (!box) return;
  if (!r.ok || !r.txt.trim()) {
    box.innerHTML = '暂无备份记录';
    return;
  }
  const escH = s => String(s || '').replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/'/g, '&#39;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  const lines = r.txt.trim().split('\n').filter(Boolean);
  box.innerHTML = lines.map(l => {
    const [name, size, time] = l.split('|');
    const en = escH(name);
    return `
      <div class="ctrl-row">
        <div style="min-width:0">
          <div style="font-weight:600;color:var(--md-on-surface)">${en}</div>
          <div style="font-size:11px;color:var(--md-on-surface-variant)">${escH(time)} · ${escH(size)} B</div>
        </div>
        <div style="display:flex;gap:6px;flex-shrink:0">
          <button class="sm" data-bact="restore" data-bname="${en}">恢复</button>
          <button class="sm error-tonal" data-bact="delete" data-bname="${en}">删除</button>
        </div>
      </div>
    `;
  }).join('');
  box.querySelectorAll('button[data-bact]').forEach(btn => {
    btn.onclick = () => {
      const n = btn.getAttribute('data-bname') || '';
      if (btn.getAttribute('data-bact') === 'restore') restoreBackup(n);
      else deleteBackup(n);
    };
  });
}

async function restoreBackup(name) {
  if (!(await uiConfirm(`确认恢复全局备份 [${name}]？`, '恢复备份'))) return;
  const r = await sh('restore', q(name));
  toast('已恢复备份: ' + name);
  await refreshTelemetry();
  await reloadSource('current');
  try {
    await chgRefreshStatus();
  } catch (e) {}
  try {
    if (cfg) localStorage.setItem('horae_last_saved_json', JSON.stringify(cfg));
  } catch (e) {}
}

const DIAG_EXPORT_DIR_KEY = 'horae_diag_export_dir';
const DIAG_EXPORT_DIR_DEFAULT = '/storage/emulated/0';

function initDiagExportDirUi() {
  const sel = $('diagExportDirSelect');
  const inp = $('diagExportDirCustom');
  if (!sel || !inp) return;
  let saved = '';
  try { saved = localStorage.getItem(DIAG_EXPORT_DIR_KEY) || ''; } catch (_) {}
  const dir = saved || DIAG_EXPORT_DIR_DEFAULT;
  const presets = ['/storage/emulated/0', '/storage/emulated/0/Download', '/storage/emulated/0/Documents'];
  if (presets.includes(dir)) {
    sel.value = dir;
    inp.style.display = 'none';
  } else {
    sel.value = '__custom__';
    inp.value = dir;
    inp.style.display = '';
  }
}

function getDiagExportDir() {
  const sel = $('diagExportDirSelect');
  const inp = $('diagExportDirCustom');
  if (!sel) return DIAG_EXPORT_DIR_DEFAULT;
  let dir = sel.value === '__custom__' ? String(inp?.value || '').trim() : sel.value;
  dir = dir.replace(/\/+$/, '');
  return dir || DIAG_EXPORT_DIR_DEFAULT;
}

function saveDiagExportDir() {
  const dir = getDiagExportDir();
  try { localStorage.setItem(DIAG_EXPORT_DIR_KEY, dir); } catch (_) {}
}

function onDiagExportDirChange() {
  const sel = $('diagExportDirSelect');
  const inp = $('diagExportDirCustom');
  if (!sel || !inp) return;
  if (sel.value === '__custom__') {
    if (!inp.value.trim()) inp.value = DIAG_EXPORT_DIR_DEFAULT;
    inp.style.display = '';
    inp.focus();
  } else {
    inp.style.display = 'none';
  }
  saveDiagExportDir();
}

async function runDiagCollect() {
  const btn = $('btnDiagCollect');
  const exportDir = getDiagExportDir();
  if (!exportDir.startsWith('/')) {
    toast('导出目录必须以 / 开头（例如 /storage/emulated/0）', 3200);
    return;
  }
  saveDiagExportDir();
  const safeDir = exportDir.replace(/'/g, "'\\''");
  if (btn) { btn.disabled = true; btn.textContent = '导出中...'; }
  try {
    let out = '';
    // 合并 stderr 到 stdout：diag_collect.sh 存在 FAIL 项时会 exit 1，
    // 若子命令有 stderr 输出，chgKsuExec 的 stderr || stdout 会丢弃 stdout 中的导出路径与摘要。
    try {
      out = await chgKsuExec(`sh "${CHG_CTL}" diag '${safeDir}' 2>&1`);
    } catch (e) {
      out = (e && e.message) ? e.message : String(e);
    }
    logOut(out || '日志导出完成');
    const a = out.match(/压缩包已生成:\s*(.+)/);
    const m = out.match(/日志文件已生成:\s*(.+)/);
    const fm = out.match(/FAIL=(\d+)/);
    const failCnt = fm ? Number(fm[1]) : 0;
    const failHint = failCnt > 0 ? `（含 ${failCnt} 项异常）` : '';
    const arc = a && a[1] ? a[1].trim() : '';
    const logf = m && m[1] ? m[1].trim() : '';
    if (arc && !arc.startsWith('<')) {
      toast('日志压缩包已导出' + failHint + ': ' + arc, 5200);
    } else if (logf) {
      toast('日志已导出' + failHint + ': ' + logf + '（压缩包打包失败）', 4800);
    } else {
      toast('导出已执行，请查看终端输出', 3200);
    }
  } finally {
    if (btn) { btn.disabled = false; btn.textContent = '导出日志'; }
  }
}

/* ==================== 初始化 ==================== */
function preloadSecondaryPanes() {
  const run = () => {
    try { chgEnsureInit(); } catch (_) {}
    try { if (typeof otherRefreshStatus === 'function') otherRefreshStatus(); } catch (_) {}
    try { if (typeof sysRefreshCpulimit === 'function') sysRefreshCpulimit(); } catch (_) {}
    try { if (typeof loadBackups === 'function') loadBackups(); } catch (_) {}
    try { initDiagExportDirUi(); } catch (_) {}
  };
  if (typeof requestIdleCallback === 'function') {
    requestIdleCallback(run, { timeout: 600 });
  } else {
    setTimeout(run, 120);
  }
}

(async function init() {
  await Promise.all([refreshTelemetry(), reloadSource('current')]);
  startTelemetryPolling();
  setTimeout(() => { checkSavedConfigDiff(); }, 0);
  preloadSecondaryPanes();
})();

/* ==================== 充电温控曲线 (FastChg Ptrace Hook) ==================== */
const CHG_CTL = '/data/adb/modules/horae_policy/webroot/chg_ctl.sh';
const CHG_PROTO_ORDER = ['SVOOC', 'PPS', 'UFCS', 'VOOC', 'PD', 'QC', 'DCP', 'SDP', 'CDP'];
const CHG_PROTO_NAMES = {
  SVOOC: 'SVOOC 超级闪充',
  PPS: 'PPS 快充',
  UFCS: 'UFCS 融合快充',
  VOOC: 'VOOC 闪充',
  PD: 'PD 充电',
  QC: 'QC 充电',
  DCP: 'DCP 标准充电',
  CDP: 'CDP 电脑高速口',
  SDP: 'SDP 标准USB口',
  WLS: 'WLS 无线充电',
  AIRVOOC: 'AIRVOOC 无线闪充',
};

let chgInited = false;
let chgPollTimer = null;
let chgCurrentFile = 'charging_hyper_mode_config.txt';
let chgEditorMode = 'visual';
let chgRawLines = [];
let chgParsedSections = [];
let chgActiveProto = 'SVOOC';
let chgSelectedIdx = 0;
let chgLiveTempDeci = 0;
let chgDraggingIdx = -1;
let chgChartBounds = null;
let chgIsDirty = false;
let chgIsBusy = false;
let chgSourceType = 'official';
let chgSourceMode = 'current';
let chgLastStatus = null;
let chgIsDualCell = localStorage.getItem('chg_dual_cell') === '1';
let chgZoomScale = 1;
let chgZoomCenterT = null;
let chgZoomCenterC = null;

function chgKsuExec(cmd) {
  return new Promise((resolve, reject) => {
    if (window.ksu && typeof window.ksu.exec === 'function') {
      const cb = 'chg_cb_' + Date.now() + '_' + Math.floor(Math.random() * 10000);
      window[cb] = (errno, stdout, stderr) => {
        delete window[cb];
        if (errno === 0) resolve(stdout || '');
        else reject(new Error(stderr || stdout || ('exit ' + errno)));
      };
      window.ksu.exec(cmd, '{}', cb);
    } else {
      reject(new Error('需要在 KernelSU WebUI 中运行'));
    }
  });
}

function chgToBase64(str) {
  const bytes = new TextEncoder().encode(str);
  let bin = '';
  for (const b of bytes) bin += String.fromCharCode(b);
  return btoa(bin);
}

function chgMarkDirty(flag) {
  chgIsDirty = flag;
}

function chgSetBusy(flag) {
  chgIsBusy = flag;
  for (const id of ['chgEnableSwitch']) {
    const el = $(id);
    if (el) el.disabled = flag;
  }
  syncFabState();
}

function chgToggleDualCell(checked) {
  chgIsDualCell = !!checked;
  localStorage.setItem('chg_dual_cell', chgIsDualCell ? '1' : '0');
  chgRenderMetrics();
}

let chgUserPickedProto = false;

function chgGetLiveShellTempDeci(s) {
  if (!s) return 0;
  const online = Number(s.usb_online) > 0;
  const fastActive = online && (Number(s.vooc_ing) > 0 || Number(s.pps_ing) > 0 || Number(s.fast_type) >= 2);
  const svT = Number(s.sv_temp) || 0;
  const shT = Number(s.shell_temp) || 0;
  if (fastActive && svT > 0 && svT < 900) return svT;
  if (shT > 0 && shT < 900) return shT;
  if (online && svT > 0 && svT < 900) return svT;
  const hEl = $('dTemp');
  const m = hEl && hEl.textContent ? hEl.textContent.match(/([\d.]+)/) : null;
  return m ? Math.round((parseFloat(m[1]) || 0) * 10) : 0;
}

function chgFormatProtocol(s) {
  if (!s || Number(s.usb_online) === 0) return '未充电';
  const ft = Number(s.fast_type) || 0;
  const ping = Number(s.pps_ing) || 0;
  const ving = Number(s.vooc_ing) || 0;
  const sub = String(s.usb_sub || '').toUpperCase();
  const typ = String(s.usb_type || '').toUpperCase();
  const vsrc = String(s.vot_src || '').toUpperCase();
  if (ping === 3 || ping === 4 || sub.includes('UFCS') || typ.includes('UFCS') || vsrc === 'UFCS_CURR' || (ving !== 1 && ft === 6)) return 'UFCS';
  if (ping === 1 || ping === 2 || sub.includes('PPS') || typ.includes('PPS') || vsrc === 'PPS_CURR' || (ving !== 1 && ft === 5)) return 'PPS';
  if (ving === 1) return ft === 1 ? 'VOOC' : 'SVOOC';
  if (ping === 5 || ping === 6) return 'SVOOC';
  if (sub === 'PD' || sub === 'PD_DRP' || typ === 'USB_PD' || (ving !== 1 && ft === 3)) return 'PD';
  if (sub.includes('QC') || typ.includes('QC') || typ === 'USB_HVDCP' || typ === 'USB_HVDCP_3' || (ving !== 1 && ft === 4)) return 'QC';
  if (ft === 1) return 'VOOC';
  if ((ft === 2 || ft >= 0x11) && (sub === 'DCP' || typ === 'USB_DCP' || sub === '')) return 'SVOOC';
  if (sub === 'DCP' || typ === 'USB_DCP') return 'DCP';
  if (sub === 'CDP' || typ === 'USB_CDP') return 'CDP';
  if (sub === 'SDP' || typ === 'USB') return 'SDP';
  return s.usb_sub || s.usb_type || '标准充电';
}

function chgRenderMetrics() {
  if (!chgLastStatus) return;
  const vbat = Number(chgLastStatus.vbat) || 0;
  const soc = Number(chgLastStatus.soc);
  const curr = Number(chgLastStatus.curr) || 0;
  const tempC = chgLiveTempDeci / 10;
  const currA = curr / 1000;
  const watts = (Math.abs(vbat) * Math.abs(curr) / 1000000) * (chgIsDualCell ? 2 : 1);
  const online = Number(chgLastStatus.usb_online) !== 0;

  const tempEl = $('chgMTemp');
  if (tempEl) {
    tempEl.textContent = tempC.toFixed(1) + '°C';
    tempEl.style.color = tempC >= 45 ? 'var(--md-error)' : tempC >= 39 ? 'var(--md-warn)' : 'var(--md-primary)';
  }

  const shellWrap = $('chgMShellWrap');
  const shellEl = $('chgMShellTemp');
  if (shellWrap && shellEl) {
    const shDeci = chgGetLiveShellTempDeci(chgLastStatus);
    const shC = shDeci > 0 ? shDeci / 10 : 0;
    if (shC > 0) {
      shellEl.textContent = shC.toFixed(1) + '°C';
      shellEl.style.color = shC >= 45 ? 'var(--md-error)' : shC >= 41 ? 'var(--md-warn)' : 'var(--md-primary)';
      shellWrap.style.display = 'inline-flex';
    } else {
      shellWrap.style.display = 'none';
    }
  }

  const pwrEl = $('chgMPower');
  if (pwrEl) {
    pwrEl.textContent = watts.toFixed(1) + ' W';
    pwrEl.style.color = online ? 'var(--md-primary)' : 'var(--md-on-surface-variant)';
  }

  const currEl = $('chgMCurr');
  if (currEl) {
    currEl.textContent = (online ? Math.abs(currA) : currA).toFixed(2) + 'A';
    currEl.style.color = online ? 'var(--md-on-surface)' : 'var(--md-warn)';
    currEl.style.fontWeight = '600';
  }

  const ibusEl = $('chgMIbus');
  if (ibusEl) {
    const ibus = Number(chgLastStatus.ibus) || 0;
    const vbus = Number(chgLastStatus.vbus) || 0;
    if (online && (ibus > 0 || vbus > 0)) {
      const parts = [];
      if (ibus > 0) parts.push('充电器电流 ' + (ibus / 1000).toFixed(2) + 'A');
      if (vbus > 0) parts.push((vbus / 1000).toFixed(2) + 'V');
      ibusEl.textContent = parts.join(' · ');
      ibusEl.style.display = 'block';
    } else {
      ibusEl.textContent = '';
      ibusEl.style.display = 'none';
    }
  }

  const socEl = $('chgMSoc');
  if (socEl) socEl.textContent = Number.isFinite(soc) && soc >= 0 ? (soc + '%') : '--%';
  const chipSocEl = $('chgMChipSoc');
  if (chipSocEl) {
    const chipSoc = chgLastStatus.chip_soc !== undefined ? Number(chgLastStatus.chip_soc) : -1;
    if (Number.isFinite(chipSoc) && chipSoc >= 0) {
      chipSocEl.textContent = '真实 ' + chipSoc + '%';
      chipSocEl.style.display = 'block';
    } else {
      chipSocEl.style.display = 'none';
    }
  }
  const vbatEl = $('chgMVbat');
  if (vbatEl) vbatEl.textContent = vbat > 0 ? ((vbat / 1000).toFixed(2) + 'V') : '--V';
  const cycWrap = $('chgMCycleWrap');
  const cycEl = $('chgMCycle');
  if (cycWrap && cycEl) {
    const cyc = chgLastStatus.cycle_count !== undefined ? Number(chgLastStatus.cycle_count) : -1;
    if (Number.isFinite(cyc) && cyc >= 0) {
      cycEl.textContent = cyc + '次';
      cycWrap.style.display = 'inline-flex';
    } else {
      cycWrap.style.display = 'none';
    }
  }

  const onlineDot = $('chgOnlineDot');
  if (onlineDot) {
    const svLoaded = !!chgLastStatus.sv_loaded;
    const svEn = Number(chgLastStatus.sv_en) === 1;
    if (online) {
      onlineDot.className = 'status-dot ok';
      onlineDot.title = (svLoaded && svEn) ? '充电中 · 调度运行中' : '充电中';
    } else if (svLoaded && svEn) {
      onlineDot.className = 'status-dot warn';
      onlineDot.title = '未充电 · 调度已开启（待机）';
    } else {
      onlineDot.className = 'status-dot err';
      onlineDot.title = svEn ? '未充电 · KO 未加载' : '未充电 · 调度未开启';
    }
    onlineDot.setAttribute('aria-label', onlineDot.title);
  }
  const protoEl = $('chgMProto');
  if (protoEl) {
    if (online) {
      const proto = chgFormatProtocol(chgLastStatus);
      const rawNego = Number(chgLastStatus.nego_pwr) || 0;
      const negoW = rawNego >= 1000 ? Math.round(rawNego / 1000) : rawNego;
      protoEl.textContent = negoW > 0 ? `${proto} · ${negoW}W` : proto;
      protoEl.style.color = 'var(--md-primary)';
      protoEl.style.display = '';
    } else {
      protoEl.textContent = '';
      protoEl.style.display = 'none';
    }
  }
  chgRenderVoters(chgLastStatus);
}

const CHG_VOTER_LABEL_MAP = {
  DEF_VOTER: '默认上限',
  SPEC_VOTER: '规格限流',
  BCC_VOTER: '智能限流',
  BCC_CURRENT_VOTER: '智能限流',
  LED_ON_VOTER: '亮屏限流',
  USER_VOTER: '用户/温控',
  HIDL_VOTER: 'HAL温控',
  FFC_VOTER: 'FFC末段',
  EIS_VOTER: 'EIS限流',
  SLOW_CHG_VOTER: '慢充限制',
  NON_STANDARD_VOTER: '非标限流',
  COOL_DOWN_VOTER: '温控降档',
  TEMP_VOTER: '温度限流',
  THERM_VOTER: '温控限流',
  BATT_CURVE_VOTER: '阶梯曲线',
  STEP_VOTER: '阶梯曲线',
  BATT_TEMP_VOTER: '电池温度',
  BATT_SOC_VOTER: '电量阶梯',
  CV_VOTER: '恒压限流',
  SHELL_TEMP_VOTER: '壳温限流',
  SKIN_VOTER: '壳温限流',
  ADAPTER_IMAX_VOTER: '适配器上限',
  CABLE_MAX_VOTER: '线缆上限',
  IC_VOTER: '芯片上限',
  WARM_FULL_VOTER: '高温满电',
  WARM_SOC_VOTER: '高温电量',
  WARM_VOL_VOTER: '高温电压',
  USBTEMP_VOTER: '接口过温',
  BTB_TEMP_OVER_VOTER: 'BTB过温',
  FLASH_MODE_VOTER: '闪充模式',
  BAD_SUB_BTB_VOTER: 'BTB异常',
  BAD_SUBBOARD_VOTER: '小板异常',
};

function svFormatDetachReason(s) {
  if (!s) return '';
  if (Number(s.sv_en) !== 1) return '已关闭';
  const fault = Number(s.sv_fault) || 0;
  if (fault & 0x20) return `高电量 ≥${Number(s.sv_soc) || 80}%`;
  if (fault & 0x08) return '过温冷却';
  if (fault & 0x10) return '主板超温';
  if (fault & 0x06) return '传感器超时';
  if (fault & 0x01) return '未充电';
  if (Number(s.sv_bypass) === 1 || Number(s.sv_limit_reason) === 6) return '防抖等待';
  const wup = Number(s.sv_wup) || 0;
  if (wup > 0) return `观测预热 ${wup}s`;
  return '';
}

function chgRenderVoters(s) {
  const row = $('chgVoterRow');
  const srcTag = $('chgVoterSrcTag');
  const pill = $('chgBottleneckPill');
  if (!row || !s) return;
  const online = Number(s.usb_online) !== 0;
  const vbatV = (Number(s.vbat) || 0) / 1000;
  const svBypass = Number(s.sv_bypass) === 1 || Number(s.sv_limit_reason) === 6;
  const svWup = Number(s.sv_wup) || 0;
  const svDetached = online && !!s.sv_loaded && Number(s.sv_en) === 1 && (svBypass || svWup > 0);
  const detachRsn = svDetached ? svFormatDetachReason(s) : '';
  let items = [];
  let srcLabel = '';
  let diagText = online ? '快充正常' : '未连接充电器';
  let diagCls = online ? 'ok' : '';

  if (online && s.vp_votes && String(s.vp_votes).includes(',')) {
    const parts = String(s.vp_votes).split(',').map(Number);
    if (parts.length >= 4 && parts.every(n => Number.isFinite(n))) {
      const [maxC, apC, tempC, fullC] = parts;
      const svVpActive = !svBypass && svWup === 0 && Number(s.sv_en) === 1 && Number(s.sv_ready) === 1 && Number(s.sv_vp_ok) === 1;
      const svRelaxActive = svVpActive && Number(s.sv_relax) === 1;
      const svApLabel = svVpActive ? (Number(s.sv_mode) === 1 ? 'FAS 目标' : '内核目标') : '上层温控';
      const svDtboLabel = svRelaxActive ? '阶梯 (FAS接管)' : '阶梯曲线';
      const fullLimValid = fullC > 0 && (tempC <= 0 || fullC < tempC);
      srcLabel = '· SVOOC (充电器电流)';
      items = [
        { label: svDtboLabel, ma: maxC * 100, text: maxC > 0 ? (maxC / 10).toFixed(1) + ' A' : '--' },
        { label: svApLabel, ma: apC * 100, text: apC > 0 ? (apC / 10).toFixed(1) + ' A' : '--' },
        { label: '电池温度', ma: tempC * 100, text: tempC > 0 ? (tempC / 10).toFixed(1) + ' A' : '--' },
        { label: '高压限流(电池)', ma: fullLimValid ? fullC * 100 : Infinity, text: fullLimValid ? (fullC / 10).toFixed(1) + ' A' : '不限' },
      ];
      const eff = Math.min(
        maxC > 0 ? maxC : Infinity,
        apC > 0 ? apC : Infinity,
        tempC > 0 ? tempC : Infinity,
        fullLimValid ? fullC : Infinity
      );
      if (fullLimValid && fullC <= eff) {
        diagText = (vbatV >= 4.4 ? '电池高压保护 ' : '高压/壳温限流 ') + (fullC / 10).toFixed(1) + 'A';
        diagCls = 'warn';
      } else if (apC > 0 && apC <= eff) {
        if (svVpActive) {
          diagText = (Number(s.sv_vp_ok) === 1
            ? (Number(s.sv_mode) === 1 ? 'FAS 闭环直控 ' : '内核曲线直控 ')
            : '内核阶梯接管 ') + (apC / 10).toFixed(1) + 'A';
          diagCls = 'ok';
        } else {
          diagText = '受限于上层温控 ' + (apC / 10).toFixed(1) + 'A';
          diagCls = 'err';
        }
      } else if (maxC > 0 && maxC <= eff) {
        if (svRelaxActive) {
          diagText = (Number(s.sv_mode) === 1 ? 'FAS 闭环直控 ' : '内核曲线直控 ') + (maxC / 10).toFixed(1) + 'A';
          diagCls = 'ok';
        } else {
          diagText = (vbatV >= 4.4 ? '高电压降档 ' : '电芯曲线上限 ') + (maxC / 10).toFixed(1) + 'A';
          diagCls = 'warn';
        }
      } else if (tempC > 0 && tempC <= eff) {
        diagText = '受限于电池温区 ' + (tempC / 10).toFixed(1) + 'A';
        diagCls = 'err';
      }
    }
  }

  if (online && items.length === 0 && s.vot_items) {
    const srcName = String(s.vot_src || '');
    const domainTag = (srcName === 'VOOC_CURR' || srcName === 'PPS_CURR' || srcName === 'UFCS_CURR' || srcName === 'WIRED_ICL')
      ? ' (充电器电流)'
      : (srcName === 'WIRED_FCC' || srcName === 'FCC') ? ' (电池电流)' : '';
    srcLabel = srcName ? ('· ' + srcName + domainTag) : '';
    const svPucActive = !svBypass && svWup === 0 && Number(s.sv_en) === 1 && Number(s.sv_ready) === 1 && (srcName === 'UFCS_CURR' || srcName === 'PPS_CURR');
    const svPucRelax = svPucActive && Number(s.sv_relax) === 1;
    const raw = String(s.vot_items).split(',').filter(Boolean);
    items = raw.map(pair => {
      const idx = pair.indexOf(':');
      const k = idx >= 0 ? pair.slice(0, idx) : pair;
      const v = idx >= 0 ? Number(pair.slice(idx + 1)) : NaN;
      let label = CHG_VOTER_LABEL_MAP[k] || k.replace(/_VOTER$/, '');
      let fasCtrl = false;
      if (svPucActive && k === 'BATT_TEMP_VOTER') {
        label = Number(s.sv_mode) === 1 ? 'FAS 控温' : '内核控温';
        fasCtrl = true;
      } else if (svPucRelax && k === 'STEP_VOTER') {
        label = '阶梯 (FAS接管)';
        fasCtrl = true;
      }
      const valid = Number.isFinite(v) && v > 0;
      return {
        label,
        ma: valid ? v : Infinity,
        text: valid ? (v >= 100 ? (v / 1000).toFixed(2).replace(/\.?0+$/, '') + ' A' : String(v)) : '--',
        fasCtrl,
      };
    });
    if (online && items.length > 0) {
      let minIt = null;
      for (const it of items) {
        if (Number.isFinite(it.ma) && (!minIt || it.ma < minIt.ma || (it.ma === minIt.ma && it.fasCtrl && !minIt.fasCtrl))) minIt = it;
      }
      if (minIt) {
        if (minIt.fasCtrl) {
          diagText = (Number(s.sv_mode) === 1 ? 'FAS 闭环直控 ' : '内核曲线直控 ') + minIt.text;
          diagCls = 'ok';
        } else {
          diagText = '受限于 ' + minIt.label + ' ' + minIt.text;
          diagCls = (minIt.ma <= 1500) ? 'err' : 'warn';
        }
      }
    }
  }
  if (svDetached) {
    const tag = svBypass ? `已脱离接管(${detachRsn})` : detachRsn;
    diagText = `${tag} · ${diagText}`;
    if (diagCls === 'ok') diagCls = 'warn';
  }
  if (srcTag) srcTag.textContent = srcLabel;
  if (pill) {
    pill.textContent = diagText;
    pill.className = 'chg-bottleneck' + (diagCls ? (' ' + diagCls) : '');
  }

  if (!online && items.length === 0) {
    row.style.gridTemplateColumns = '1fr';
    row.innerHTML = '<div class="tele-cell"><div class="tele-label">限流明细</div><div class="tele-val" style="color:var(--md-on-surface-variant)">未连接充电器</div></div>';
    return;
  }

  if (items.length === 0) {
    row.style.gridTemplateColumns = '1fr';
    row.innerHTML = '<div class="tele-cell"><div class="tele-label">限流明细</div><div class="tele-val">--</div></div>';
    return;
  }

  const esc = str => String(str).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  const positiveVals = items.map(it => it.ma).filter(v => Number.isFinite(v) && v > 0);
  const minMa = positiveVals.length ? Math.min(...positiveVals) : null;
  const cols = Math.min(Math.max(items.length, 1), 4);
  row.style.gridTemplateColumns = `repeat(${cols}, 1fr)`;
  row.innerHTML = items.map(it => {
    const isMin = online && minMa !== null && it.ma === minMa;
    const valColor = isMin ? '' : (online ? 'color:var(--md-primary)' : 'color:var(--md-on-surface-variant)');
    return `<div class="tele-cell${isMin ? ' voter-min' : ''}">` +
      `<div class="tele-label">${esc(it.label)}</div>` +
      `<div class="tele-val" style="${valColor}">${esc(it.text)}</div>` +
      `</div>`;
  }).join('');
}

let _chgStatusLoading = false;

async function chgRefreshStatus() {
  if (_chgStatusLoading) return;
  _chgStatusLoading = true;
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" status`);
    const s = JSON.parse(out.trim());
    chgLastStatus = s;
    const nextTemp = Number(s.temp) || 0;
    const tempChanged = nextTemp !== chgLiveTempDeci;
    chgLiveTempDeci = nextTemp;
    chgRenderMetrics();
    const sw = $('chgEnableSwitch');
    if (sw && !chgIsBusy && !_chgSwitchesDirty) sw.checked = !!s.injected;
    const badge = $('chgInjectBadge');
    if (badge) {
      if (s.injected) {
        badge.textContent = 'Hook 已注入';
        badge.style.backgroundColor = 'var(--md-primary-container)';
        badge.style.color = 'var(--md-on-primary-container)';
      } else {
        badge.textContent = '未注入 (原厂)';
        badge.style.backgroundColor = 'var(--md-surface-container-highest)';
        badge.style.color = 'var(--md-on-surface-variant)';
      }
    }
    const mtkCard = $('mtkChgCoolerCard');
    if (mtkCard) {
      if (s.mtk_supported) {
        mtkCard.style.display = '';
        mtkCard.style.opacity = '';
        mtkCard.style.pointerEvents = '';
        const mtkSw = $('mtkChgDisableSwitch');
        if (mtkSw) {
          mtkSw.disabled = false;
          if (!chgIsBusy && !_chgSwitchesDirty) mtkSw.checked = !!s.mtk_chg_disabled;
        }
        const mtkBadge = $('mtkChgBadge');
        if (mtkBadge) {
          if (s.mtk_chg_disabled) {
            mtkBadge.textContent = '已关闭限流';
            mtkBadge.style.backgroundColor = 'var(--md-primary-container)';
            mtkBadge.style.color = 'var(--md-on-primary-container)';
          } else {
            mtkBadge.textContent = '原厂生效';
            mtkBadge.style.backgroundColor = 'var(--md-surface-container-highest)';
            mtkBadge.style.color = 'var(--md-on-surface-variant)';
          }
        }
        const mtkSub = $('mtkChgSub');
        if (mtkSub) {
          const apC = ((Number(s.ap_ntc) || 0) / 1000).toFixed(1);
          const st = Number(s.mtk_cooler_state) || 0;
          mtkSub.textContent = `劫持 thermal_core · 主板 ap_ntc ${apC}°C · 限流档位 ${st}（原厂 43°C 起限）`;
        }
      } else {
        mtkCard.style.display = '';
        mtkCard.style.opacity = '0.5';
        mtkCard.style.pointerEvents = 'none';
        const mtkSw = $('mtkChgDisableSwitch');
        if (mtkSw) {
          mtkSw.disabled = true;
          mtkSw.checked = false;
        }
        const mtkBadge = $('mtkChgBadge');
        if (mtkBadge) {
          mtkBadge.textContent = '不支持';
          mtkBadge.style.backgroundColor = 'var(--md-surface-container-highest)';
          mtkBadge.style.color = 'var(--md-on-surface-variant)';
        }
        const mtkSub = $('mtkChgSub');
        if (mtkSub) mtkSub.textContent = '未检测到 MTK 充电温控节点';
      }
    }
    const votCard = $('votableCard');
    if (votCard) {
      if (s.votable_supported) {
        votCard.style.display = '';
        const wr = !!s.votable_writable;
        const pBadge = $('votablePermBadge');
        if (pBadge) {
          pBadge.textContent = wr ? (s.cd_force_active ? '强控生效中' : '可强控') : '仅监控 · 内核只读';
          pBadge.style.backgroundColor = (wr && (s.cd_force_active || s.chg_force_active))
            ? 'var(--md-primary-container)'
            : 'var(--md-surface-container-highest)';
          pBadge.style.color = (wr && (s.cd_force_active || s.chg_force_active))
            ? 'var(--md-on-primary-container)'
            : 'var(--md-on-surface-variant)';
        }
        const cdSw = $('votableCooldownSwitch');
        if (cdSw && !chgIsBusy) {
          cdSw.checked = !!s.cd_force_active && Number(s.cd_force_val) === 0;
          cdSw.disabled = !wr;
        }
        const vSub = $('votableSub');
        if (vSub) {
          const cdText = s.cd_eff || '--';
          const chgText = s.chg_vname ? `${s.chg_vname}: ${s.chg_eff || '--'}` : '电流投票: --';
          vSub.textContent = `COOL_DOWN: ${cdText} · ${chgText}`;
        }
        const currCtrl = $('votableCurrCtrl');
        if (currCtrl) {
          currCtrl.style.opacity = wr ? '1' : '0.45';
          ['votableCurrSelect', 'votableCurrInput', 'btnVotableApply', 'btnVotableClear'].forEach(id => {
            const el = $(id);
            if (el) el.disabled = !wr;
          });
        }
      } else {
        votCard.style.display = 'none';
      }
    }
    const svCard = $('svoocTuneCard');
    if (svCard) {
      svCard.style.display = '';
      const koBadge = $('svoocKoBadge');
      const svBadge = $('svoocTuneBadge');
      const svSub = $('svoocTuneSub');
      const svSw = $('svoocTuneSwitch');
      const hasKo = !!s.sv_ko;
      const loaded = !!s.sv_loaded;
      const en = Number(s.sv_en) === 1;
      const ready = Number(s.sv_ready) === 1;
      const kpOk = Number(s.sv_kp_ok) === 1;
      const att = Number(s.sv_att) === 1;
      const drvMismatch = loaded && att && !kpOk;
      const kverStr = s.sv_kver || s.sv_ko_tag || '未知内核';
      const errStr = (s.sv_err || '').trim();
      const banner = $('svKoMismatchBanner');
      if (koBadge) {
        if (drvMismatch) {
          koBadge.textContent = '驱动不兼容';
          koBadge.style.backgroundColor = 'var(--md-error-container)';
          koBadge.style.color = 'var(--md-error)';
        } else if (loaded) {
          const tag = s.sv_ko_tag ? ` (${s.sv_ko_tag})` : '';
          koBadge.textContent = `KO 已加载${tag}`;
          koBadge.style.backgroundColor = 'var(--chg-ok-bg)';
          koBadge.style.color = 'var(--chg-ok)';
        } else if (hasKo) {
          koBadge.textContent = 'KO 加载失败/不匹配';
          koBadge.style.backgroundColor = 'var(--md-error-container)';
          koBadge.style.color = 'var(--md-error)';
        } else {
          koBadge.textContent = '机型内核未适配';
          koBadge.style.backgroundColor = 'var(--md-error-container)';
          koBadge.style.color = 'var(--md-error)';
        }
      }
      if (banner) {
        if (!hasKo && !loaded) {
          banner.style.display = 'block';
          banner.textContent = `当前机型内核 (${kverStr}) 未适配：模块仅内置 5.10 / 5.15 / 6.1 / 6.6 / 6.12 (4K/16K) 的 OPPO/一加/真我零售内核模块，充电内核接管不可用（Horae 温控策略仍可正常使用）。`;
        } else if (hasKo && !loaded) {
          banner.style.display = 'block';
          banner.textContent = `svooc_tune.ko 加载失败，与当前内核 (${kverStr}) 不匹配${errStr ? '：' + errStr : ''}。可尝试在「设置」点击热重载内核模块，或导出日志反馈适配。`;
        } else if (drvMismatch) {
          banner.style.display = 'block';
          banner.textContent = `内核模块已加载，但未检测到适配的 OPPO/一加/真我快充驱动符号（kp_ok=0），当前机型不支持内核控流接管（仅 Horae 温控可用）。`;
        } else {
          banner.style.display = 'none';
          banner.textContent = '';
        }
      }
      if (svSw && !chgIsBusy && !_chgSwitchesDirty) {
        svSw.checked = loaded && en;
        svSw.disabled = !hasKo && !loaded;
      }
      if (svSub) {
        const svBypass = Number(s.sv_bypass) === 1 || Number(s.sv_limit_reason) === 6;
        const svWup = Number(s.sv_wup) || 0;
        if (!hasKo && !loaded) {
          svSub.textContent = `当前内核 (${kverStr}) 未找到匹配的 svooc_tune.ko`;
        } else if (hasKo && !loaded) {
          svSub.textContent = errStr ? `加载失败: ${errStr}` : '内核模块未加载（KMI 不匹配或被安全拦截）';
        } else if (drvMismatch) {
          svSub.textContent = '未命中本机快充驱动接口（非支持机型/驱动架构）';
        } else if (loaded && en && Number(s.usb_online) > 0 && svBypass) {
          const rsn = svFormatDetachReason(s) || '安全旁路';
          svSub.textContent = `已脱离接管（${rsn}）· 已交还原厂控制`;
        } else if (loaded && en && Number(s.usb_online) > 0 && svWup > 0) {
          svSub.textContent = `原厂观测预热中 (${svWup}s) · 暂不干预电流`;
        } else if (Number(s.sv_vp_ok) === 1) {
          const modeTxt = 'FAS(温度优先)'; // HIDE_PROBE_MODE
          const cur = (loaded && en && ready && Number(s.usb_online) > 0 && Number(s.sv_out) > 0)
            ? ` · 壳温 ${(chgGetLiveShellTempDeci(s)/10).toFixed(1)}°C → ${(Number(s.sv_out)/10).toFixed(1)}A`
            : '';
          svSub.textContent = `voocphy 直控已就绪 · ${modeTxt}${cur}`;
        } else {
          const isMa = Number(s.sv_max) > 100;
          const unit = isMa ? 'mA' : '档';
          const bnd = ready ? `[${s.sv_min}..${s.sv_max}${unit}] (原厂红线 ${(Number(s.sv_smax)/10).toFixed(1)}°C)` : '插电触发一次后自动探测';
          const cur = (loaded && en && ready && Number(s.usb_online) > 0 && Number(s.sv_out) > 0) ? ` · 当前壳温 ${(chgGetLiveShellTempDeci(s)/10).toFixed(1)}°C → ${s.sv_out}${unit}` : '';
          svSub.textContent = `${isMa ? '原厂电流范围' : '原厂档位范围'}: ${bnd}${cur}`;
        }
      }
      if ((hasKo || loaded) && !_svTuneUserEditing && !chgIsBusy) {
        if ($('svStepsInput') && s.sv_steps) $('svStepsInput').value = s.sv_steps;
        if ($('svHoldInput') && s.sv_hold !== undefined) $('svHoldInput').value = s.sv_hold;
        if ($('svHystInput') && s.sv_hyst !== undefined) $('svHystInput').value = svDeciToStr(s.sv_hyst);
        if ($('svSlopeInput') && s.sv_slope !== undefined) $('svSlopeInput').value = svDeciToStr(s.sv_slope);
        if ($('svSafeTempInput') && s.sv_safe !== undefined) {
          const v = svDeciToStr(s.sv_safe);
          $('svSafeTempInput').value = v;
          if ($('svSafeTempSlider')) $('svSafeTempSlider').value = v;
        }
        if ($('svBattTempInput') && s.sv_btemp !== undefined) {
          const v = svDeciToStr(s.sv_btemp);
          $('svBattTempInput').value = v;
          if ($('svBattTempSlider')) $('svBattTempSlider').value = v;
        }
        if ($('svCoolHystInput') && s.sv_cool !== undefined) {
          const v = svDeciToStr(s.sv_cool);
          $('svCoolHystInput').value = v;
          if ($('svCoolHystSlider')) $('svCoolHystSlider').value = v;
        }
        if ($('svStopSocInput') && s.sv_soc !== undefined) {
          $('svStopSocInput').value = s.sv_soc;
          if ($('svStopSocSlider') && Number(s.sv_soc) >= 50) $('svStopSocSlider').value = s.sv_soc;
        }
        if ($('svBypassLedSwitch') && s.sv_led !== undefined) $('svBypassLedSwitch').checked = Number(s.sv_led) === 1;
        if ($('svBypassSmartSwitch') && s.sv_smart !== undefined) $('svBypassSmartSwitch').checked = Number(s.sv_smart) === 1;
        // HIDE_PROBE_MODE: 回显恒为 FAS，不再暴露设备可能残留的探进值
        if ($('svCtrlModeSelect')) {
          $('svCtrlModeSelect').value = '1';
          svOnModeChange();
        }
        if ($('svTargetTempInput') && s.sv_target_t !== undefined) {
          const v = svDeciToStr(s.sv_target_t);
          $('svTargetTempInput').value = v;
          if ($('svTargetTempSlider')) $('svTargetTempSlider').value = v;
        }
        if ($('svPidProfileSelect') && s.sv_pid_prof !== undefined) {
          svSetPidProfile(s.sv_pid_prof, false);
        }
        if ($('svProtoModeSelect') && s.sv_proto !== undefined) {
          svSetProtoMode(s.sv_proto, false);
        }
        svUpdateSliderHints();
      }
      /*
       * 系统设置页内核状态与日志开关独立于充电页参数编辑态（_svTuneUserEditing），
       * 避免在充电页微调未保存时切到系统设置导致状态卡死；仅受 _sysSvLogBusy 防止开关操作竞态回弹。
       */
      if (!_sysSvLogBusy) {
        if ($('svDebugLogSwitch') && s.sv_debug !== undefined) $('svDebugLogSwitch').checked = Number(s.sv_debug) === 1;
        if ($('svFasLogSwitch') && s.sv_fas_log !== undefined) $('svFasLogSwitch').checked = Number(s.sv_fas_log) === 1;
      }
      const sysKoSub = $('sysSvKoSub');
      if (sysKoSub) {
        if (!s.sv_loaded) sysKoSub.textContent = !s.sv_ko ? `svooc_tune.ko · 当前内核 (${kverStr}) 未适配` : (errStr ? `svooc_tune.ko · 加载失败 (${errStr})` : 'svooc_tune.ko · 未加载/不匹配');
        else if (drvMismatch) sysKoSub.textContent = 'svooc_tune.ko · 已加载但本机快充驱动不兼容';
        else if (Number(s.sv_att) === 1) sysKoSub.textContent = 'svooc_tune.ko · 已加载 · 充电控温探针已挂载';
        else sysKoSub.textContent = 'svooc_tune.ko · 已加载 · 非充电态（零探针待机）';
      }
      const fasTel = $('svFasTelemetry');
      if (fasTel) {
        const isFas = Number(s.sv_mode) !== 0;
        const hasShell = Number(s.shell_temp) > 0;
        const chTag = hasShell ? '三通道(后壳+电芯+主板)' : '双通道(电芯+主板)';
        const rsnMap = ['', '壳温主导', '电芯主导', 'AP护栏锁升', '外热/游戏锁升', '原厂CV恒压', '安全旁路'];
        const svBypass = Number(s.sv_bypass) === 1 || Number(s.sv_limit_reason) === 6;
        const svWup = Number(s.sv_wup) || 0;
        if (loaded && en && isFas && Number(s.usb_online) > 0) {
          const sl = (Number(s.sv_slope_now || 0) / 10).toFixed(1);
          const pw = (Number(s.sv_pwr_mw || 0) / 1000).toFixed(1);
          if (svBypass) {
            const det = svFormatDetachReason(s) || '安全旁路';
            fasTel.textContent = `${chTag} · 已脱离接管 (${det}) · 功率 ${pw}W`;
          } else if (svWup > 0) {
            fasTel.textContent = `${chTag} · 原厂观测预热 (${svWup}s) · 功率 ${pw}W`;
          } else {
            const rsn = rsnMap[Number(s.sv_limit_reason || 0)] || '';
            const extNum = Number(s.sv_ext_heat || 0);
            const ext = extNum === 1 ? ' · ⚠️ 游戏SoC外热' : (extNum === 2 ? ' · ⚠️ 散热受限' : '');
            const rsnTxt = rsn ? ` · [${rsn}]` : '';
            fasTel.textContent = `${chTag} · 温升 ${Number(sl) > 0 ? '+' : ''}${sl}°C/分 · 功率 ${pw}W${rsnTxt}${ext}`;
          }
        } else {
          fasTel.textContent = `${chTag} · 自动屏蔽外部软限流（严格保留旁路充电与红线）`;
        }
      }
      // HIDE_PROBE_MODE: 探进遥测面板已移除，不再更新
    }
    const protoSwitched = chgAutoMatchLiveProto(s);
    if (!protoSwitched && chgEditorMode === 'visual' && tempChanged && chgDraggingIdx === -1) chgRenderChart();
    chgRenderProtoBar();
    chgUpdateSourceBtns();
  } catch (e) {
    const badge = $('chgInjectBadge');
    if (badge) {
      badge.textContent = '读取失败';
      badge.style.backgroundColor = 'var(--md-error-container)';
      badge.style.color = 'var(--md-on-error-container)';
    }
  } finally {
    _chgStatusLoading = false;
  }
}

async function chgSysCtrl(act) {
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" ${act}`);
    logOut(out || 'OK');
    const msg = act === 'svooc_tune_reload' ? '已热重载 SVOOC 内核模块'
      : (act === 'reload' ? '已重启充电服务' : '操作已执行');
    toast(msg);
    await chgRefreshStatus();
  } catch (e) {
    logOut('内核/充电控制失败: ' + e.message);
    toast('操作失败: ' + e.message);
  }
}

let _sysSvLogBusy = false;

async function sysToggleSvLog(kind, checked) {
  const sw = $(kind === 'debug' ? 'svDebugLogSwitch' : 'svFasLogSwitch');
  const dbg = $('svDebugLogSwitch')?.checked ? 1 : 0;
  const flog = $('svFasLogSwitch')?.checked ? 1 : 0;
  _sysSvLogBusy = true;
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" svooc_tune_set_log ${dbg} ${flog}`);
    if (out && out.includes('ERR:')) throw new Error(out.trim());
    const name = kind === 'debug' ? '内核调试日志 (dmesg)' : 'FAS 内存环日志';
    toast(`${name}已${checked ? '开启' : '关闭'}`);
  } catch (e) {
    if (sw) sw.checked = !checked;
    toast('日志开关更新失败: ' + e.message);
  } finally {
    _sysSvLogBusy = false;
    await chgRefreshStatus();
  }
}

function chgParseConfigText(text) {
  chgRawLines = text.replace(/\r\n/g, '\n').split('\n');
  chgParsedSections = [];
  let cur = null;
  chgRawLines.forEach((line, idx) => {
    const t = line.trim();
    if (t.endsWith('_THERMAL_CONTROL_START')) {
      cur = { name: t.replace('_THERMAL_CONTROL_START', ''), startIdx: idx, endIdx: -1, rows: [] };
    } else if (t.endsWith('_THERMAL_CONTROL_END') && cur) {
      cur.endIdx = idx;
      chgParsedSections.push(cur);
      cur = null;
    } else if (cur && /^\d+\s*,\s*\d+\s*,\s*\d+$/.test(t)) {
      const parts = t.split(',').map(x => x.trim());
      cur.rows.push({ temp: Number(parts[0]), curr: Number(parts[1]), hyst: Number(parts[2]) });
    }
  });
  chgParsedSections.sort((a, b) => {
    const ia = CHG_PROTO_ORDER.indexOf(a.name);
    const ib = CHG_PROTO_ORDER.indexOf(b.name);
    return (ia === -1 ? 99 : ia) - (ib === -1 ? 99 : ib);
  });
  if (!chgParsedSections.find(s => s.name === chgActiveProto) && chgParsedSections.length) {
    chgActiveProto = chgParsedSections[0].name;
  }
  chgSelectedIdx = 0;
}

function chgGetActiveSection() {
  return chgParsedSections.find(s => s.name === chgActiveProto) || null;
}

function chgSerializeVisualToText() {
  const out = [...chgRawLines];
  const byLine = [...chgParsedSections].sort((a, b) => b.startIdx - a.startIdx);
  for (const sec of byLine) {
    if (sec.endIdx <= sec.startIdx) continue;
    const newRows = sec.rows.map(r => {
      const h = String(Math.max(0, Math.round(r.hyst))).padStart(2, '0');
      return `${Math.round(r.temp)},${Math.round(r.curr)},${h}`;
    });
    out.splice(sec.startIdx + 1, sec.endIdx - sec.startIdx - 1, ...newRows);
  }
  return out.join('\n');
}

function chgAutoMatchLiveProto(s) {
  if (chgUserPickedProto || chgIsDirty || chgDraggingIdx !== -1 || !chgParsedSections.length) return false;
  if (!s || Number(s.usb_online) === 0) return false;
  const live = chgFormatProtocol(s);
  if (!live || live === chgActiveProto) return false;
  if (!chgParsedSections.some(sec => sec.name === live)) return false;
  chgSelectProto(live, false);
  return true;
}

function chgRenderProtoBar() {
  const sel = $('chgProtoSelect');
  if (!sel) return;
  const liveProto = (chgLastStatus && Number(chgLastStatus.usb_online) !== 0) ? chgFormatProtocol(chgLastStatus) : '';
  sel.innerHTML = chgParsedSections.map(s => {
    const label = CHG_PROTO_NAMES[s.name] || s.name;
    const maxCurr = s.rows.length ? Math.max(...s.rows.map(r => r.curr)) : 0;
    const currTag = maxCurr > 0 ? ` · 最高 ${(maxCurr / 1000).toFixed(1)}A` : '';
    const liveTag = (liveProto && s.name === liveProto) ? ' · 当前' : '';
    return `<option value="${s.name}" ${s.name === chgActiveProto ? 'selected' : ''}>${label} (${s.rows.length}档${currTag}${liveTag})</option>`;
  }).join('');
}

function chgUpdateZoomBadge() {
  const btn = $('chgBtnZoomReset');
  if (btn) btn.textContent = chgZoomScale.toFixed(1) + 'x';
}

function chgResetZoom() {
  chgZoomScale = 1;
  chgZoomCenterT = null;
  chgZoomCenterC = null;
  chgUpdateZoomBadge();
  chgRenderChart();
}

function chgZoomChart(factor, anchorT, anchorC) {
  if (!chgChartBounds) return;
  const nextScale = Math.max(1, Math.min(5, chgZoomScale * factor));
  if (nextScale === 1) {
    chgResetZoom();
    return;
  }
  const { minT, maxT, minC, maxC, baseMinT, baseMaxT, baseMinC, baseMaxC } = chgChartBounds;
  const curCenterT = (minT + maxT) / 2;
  const curCenterC = (minC + maxC) / 2;
  if (anchorT !== undefined && anchorC !== undefined) {
    chgZoomCenterT = anchorT + (curCenterT - anchorT) * (chgZoomScale / nextScale);
    chgZoomCenterC = anchorC + (curCenterC - anchorC) * (chgZoomScale / nextScale);
  } else if (chgZoomCenterT === null) {
    const sec = chgGetActiveSection();
    const sel = sec && sec.rows[chgSelectedIdx];
    chgZoomCenterT = sel ? sel.temp : (baseMinT + baseMaxT) / 2;
    chgZoomCenterC = sel ? sel.curr : (baseMinC + baseMaxC) / 2;
  }
  chgZoomScale = nextScale;
  chgUpdateZoomBadge();
  chgRenderChart();
}

function chgSelectProto(name, fromUser) {
  if (fromUser) chgUserPickedProto = true;
  chgActiveProto = name;
  chgSelectedIdx = 0;
  chgResetZoom();
  chgRenderProtoBar();
  chgRenderChart();
  chgRenderNodePanel();
  chgSyncCurveSliderFromActive();
}

function chgSelectRow(idx) {
  const sec = chgGetActiveSection();
  if (!sec || !sec.rows[idx]) return;
  chgSelectedIdx = idx;
  document.querySelectorAll('#chgNodePanel .chg-lvl-row').forEach((row, i) => {
    row.classList.toggle('active-lvl', i === idx);
  });
  chgRenderChart();
}

function chgRenderChart() {
  const svg = $('chgCurveSvg');
  if (!svg) return;
  const sec = chgGetActiveSection();
  if (!sec || !sec.rows.length) {
    svg.innerHTML = '<text x="300" y="180" text-anchor="middle" fill="var(--md-on-surface-variant)" font-size="14">该协议暂无曲线数据</text>';
    return;
  }

  const rows = sec.rows;
  if (chgSelectedIdx >= rows.length) chgSelectedIdx = rows.length - 1;

  const pad = { l: 42, r: 22, t: 26, b: 30 };
  const W = 460, H = 320;
  const pw = W - pad.l - pad.r;
  const ph = H - pad.t - pad.b;

  const temps = rows.map(r => r.temp);
  const minHystT = Math.min(...rows.map(r => r.temp - (r.hyst || 0)));
  const currs = rows.map(r => r.curr);
  const rawMinT = Math.min(...temps, minHystT);
  const rawMaxT = Math.max(...temps);
  const baseMinT = rawMinT - 10;
  const baseMaxT = Math.max(rawMinT + 25, rawMaxT + 10);
  const baseMaxC = Math.max(2000, Math.ceil((Math.max(...currs) + 500) / 1000) * 1000);
  const baseMinC = 0;

  let minT = baseMinT, maxT = baseMaxT, minC = baseMinC, maxC = baseMaxC;
  if (chgZoomScale > 1.001) {
    const spanT = Math.max(15, (baseMaxT - baseMinT) / chgZoomScale);
    const spanC = Math.max(1000, (baseMaxC - baseMinC) / chgZoomScale);
    const cT = chgZoomCenterT !== null ? chgZoomCenterT : (baseMinT + baseMaxT) / 2;
    const cC = chgZoomCenterC !== null ? chgZoomCenterC : (baseMinC + baseMaxC) / 2;
    minT = Math.max(baseMinT - 10, Math.min(baseMaxT + 10 - spanT, cT - spanT / 2));
    maxT = minT + spanT;
    minC = Math.max(0, Math.min(baseMaxC - spanC, cC - spanC / 2));
    maxC = minC + spanC;
    chgZoomCenterT = (minT + maxT) / 2;
    chgZoomCenterC = (minC + maxC) / 2;
  }

  chgChartBounds = { pad, W, H, pw, ph, minT, maxT, minC, maxC, baseMinT, baseMaxT, baseMinC, baseMaxC };

  const xOf = t => pad.l + ((t - minT) / Math.max(5, maxT - minT)) * pw;
  const yOf = c => pad.t + ph - ((c - minC) / Math.max(500, maxC - minC)) * ph;

  const parts = [];
  parts.push(`<defs>
    <linearGradient id="chgAreaGrad" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="var(--md-primary)" stop-opacity="0.28"/>
      <stop offset="100%" stop-color="var(--md-primary)" stop-opacity="0.02"/>
    </linearGradient>
    <clipPath id="chgPlotClip">
      <rect x="${pad.l - 12}" y="${pad.t - 12}" width="${pw + 24}" height="${ph + 24}"/>
    </clipPath>
  </defs>`);

  const ySteps = 4;
  for (let i = 0; i <= ySteps; i++) {
    const c = minC + ((maxC - minC) / ySteps) * i;
    const y = yOf(c);
    parts.push(`<line x1="${pad.l}" y1="${y}" x2="${W - pad.r}" y2="${y}" stroke="var(--md-outline-variant)" stroke-opacity="0.45" stroke-dasharray="3,4"/>`);
    parts.push(`<text x="${pad.l - 5}" y="${y + 4}" text-anchor="end" fill="var(--md-on-surface-variant)" font-size="11.5">${(c / 1000).toFixed(1)}A</text>`);
  }

  const tSpan = maxT - minT;
  const tStep = tSpan <= 25 ? 5 : 10;
  const firstTick = Math.ceil(minT / tStep) * tStep;
  for (let t = firstTick; t <= maxT; t += tStep) {
    const x = xOf(t);
    parts.push(`<line x1="${x}" y1="${pad.t}" x2="${x}" y2="${H - pad.b}" stroke="var(--md-outline-variant)" stroke-opacity="0.35" stroke-dasharray="3,4"/>`);
    const label = tStep === 5 ? (t / 10).toFixed(1) : (t / 10).toFixed(0);
    parts.push(`<text x="${x}" y="${H - pad.b + 18}" text-anchor="middle" fill="var(--md-on-surface-variant)" font-size="11.5">${label}℃</text>`);
  }

  const isCpProto = (sec.name === 'SVOOC' || sec.name === 'VOOC' || sec.name === 'PPS' || sec.name === 'UFCS');
  const axisHintEl = $('chgChartAxisHint');
  if (axisHintEl) {
    axisHintEl.innerHTML = isCpProto
      ? '曲线纵轴为 <b>电荷泵输入电流 (ibus)</b>：2:1 降压时<b>入电池电流 ≈ 设定值 × 2</b>（例：3.5A 档 ≈ 6.5A 入电池；1:1 直充约 × 1）'
      : '曲线纵轴为 <b>有线充电电流上限 (A)</b>';
  }

  parts.push(`<g clip-path="url(#chgPlotClip)">`);
  const svLiveT = chgGetLiveShellTempDeci(chgLastStatus);
  const chartLiveT = (svLiveT > 0 && svLiveT < 900) ? svLiveT : chgLiveTempDeci;
  const liveLblPrefix = (svLiveT > 0 && svLiveT < 900) ? '壳温' : '电池';
  const hasLiveT = chartLiveT > 0 && chartLiveT < 900;
  if (hasLiveT && chartLiveT >= minT && chartLiveT <= maxT) {
    const lx = xOf(chartLiveT);
    parts.push(`<line x1="${lx}" y1="${pad.t}" x2="${lx}" y2="${H - pad.b}" stroke="var(--chg-ok)" stroke-width="1.8" stroke-dasharray="4,3"/>`);
  }

  const sortedForLine = [...rows].sort((a, b) => a.temp - b.temp);
  const firstPtX = xOf(sortedForLine[0].temp);
  const firstPtY = yOf(sortedForLine[0].curr);
  if (firstPtX > pad.l) {
    parts.push(`<line x1="${pad.l}" y1="${firstPtY.toFixed(1)}" x2="${firstPtX.toFixed(1)}" y2="${firstPtY.toFixed(1)}" stroke="var(--md-primary)" stroke-width="2.4" stroke-dasharray="5,4" opacity="0.7"/>`);
  }
  const pts = sortedForLine.map(r => `${xOf(r.temp).toFixed(1)},${yOf(r.curr).toFixed(1)}`);
  const areaPts = [`${pad.l.toFixed(1)},${yOf(minC).toFixed(1)}`, `${pad.l.toFixed(1)},${firstPtY.toFixed(1)}`, ...pts, `${xOf(sortedForLine[sortedForLine.length - 1].temp).toFixed(1)},${yOf(minC).toFixed(1)}`];
  parts.push(`<polygon points="${areaPts.join(' ')}" fill="url(#chgAreaGrad)"/>`);
  parts.push(`<polyline points="${pts.join(' ')}" fill="none" stroke="var(--md-primary)" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/>`);

  rows.forEach((r, idx) => {
    const x = xOf(r.temp);
    const y = yOf(r.curr);
    const isSel = idx === chgSelectedIdx;
    const hx = xOf(r.temp - r.hyst);
    if (hx < x) {
      parts.push(`<line x1="${hx}" y1="${y}" x2="${x}" y2="${y}" stroke="var(--chg-warn)" stroke-width="2" stroke-dasharray="3,3" opacity="0.85"/>`);
      parts.push(`<circle cx="${hx}" cy="${y}" r="2.2" fill="var(--chg-warn)" opacity="0.85"/>`);
    }
    if (isSel) {
      parts.push(`<circle cx="${x}" cy="${y}" r="11" fill="var(--md-primary)" opacity="0.22"/>`);
    }
    parts.push(`<circle cx="${x}" cy="${y}" r="${isSel ? 6.5 : 5}" fill="${isSel ? 'var(--md-primary)' : 'var(--md-surface-container-lowest)'}" stroke="var(--md-primary)" stroke-width="2.5" style="cursor:grab;"/>`);
    const tier = idx % 3;
    const offsetY = tier === 0 ? -11 : (tier === 1 ? 17 : -24);
    const labelY = Math.min(H - pad.b - 6, Math.max(pad.t + 12, y + offsetY));
    const labelX = Math.min(W - pad.r - 24, Math.max(pad.l + 24, x));
    parts.push(`<text x="${labelX}" y="${labelY}" text-anchor="middle" fill="${isSel ? 'var(--md-primary)' : 'var(--md-on-surface)'}" font-size="${isSel ? 11.5 : 10.5}" font-weight="${isSel ? 700 : 600}">${(r.temp / 10).toFixed(1)}℃/${(r.curr / 1000).toFixed(1)}A</text>`);
  });
  parts.push(`</g>`);

  if (hasLiveT) {
    if (chartLiveT < minT) {
      parts.push(`<line x1="${pad.l + 1}" y1="${pad.t}" x2="${pad.l + 1}" y2="${H - pad.b}" stroke="var(--chg-ok)" stroke-width="2" stroke-dasharray="3,3"/>`);
      parts.push(`<text x="${W - pad.r}" y="${pad.t - 10}" text-anchor="end" fill="var(--chg-ok)" font-size="12.5" font-weight="700">◀ ${liveLblPrefix} ${(chartLiveT / 10).toFixed(1)}℃ (满速档)</text>`);
    } else if (chartLiveT > maxT) {
      parts.push(`<line x1="${W - pad.r - 1}" y1="${pad.t}" x2="${W - pad.r - 1}" y2="${H - pad.b}" stroke="var(--md-error)" stroke-width="2" stroke-dasharray="3,3"/>`);
      parts.push(`<text x="${W - pad.r}" y="${pad.t - 10}" text-anchor="end" fill="var(--md-error)" font-size="12.5" font-weight="700">${liveLblPrefix} ${(chartLiveT / 10).toFixed(1)}℃ ▶</text>`);
    } else {
      parts.push(`<text x="${W - pad.r}" y="${pad.t - 10}" text-anchor="end" fill="var(--chg-ok)" font-size="12.5" font-weight="700">${liveLblPrefix} ${(chartLiveT / 10).toFixed(1)}℃</text>`);
    }
  }

  svg.innerHTML = parts.join('');
}

function chgInitChartDrag() {
  const svg = $('chgCurveSvg');
  if (!svg) return;

  const clientToSvg = (clientX, clientY) => {
    const rect = svg.getBoundingClientRect();
    return {
      x: ((clientX - rect.left) / rect.width) * 460,
      y: ((clientY - rect.top) / rect.height) * 320
    };
  };

  const activePointers = new Map();
  let pinchStartDist = 0;
  let pinchStartScale = 1;
  let isPanning = false;
  let panStartPt = null;
  let panStartCenterT = 0;
  let panStartCenterC = 0;

  svg.addEventListener('pointerdown', (e) => {
    const sec = chgGetActiveSection();
    if (!sec || !sec.rows.length || !chgChartBounds) return;
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
    try { svg.setPointerCapture(e.pointerId); } catch (_) {}

    if (activePointers.size === 2) {
      chgDraggingIdx = -1;
      isPanning = false;
      const pts = Array.from(activePointers.values());
      pinchStartDist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
      pinchStartScale = chgZoomScale;
      e.preventDefault();
      return;
    }

    if (activePointers.size === 1) {
      const pt = clientToSvg(e.clientX, e.clientY);
      const { pad, pw, ph, minT, maxT, minC, maxC } = chgChartBounds;
      const xOf = t => pad.l + ((t - minT) / Math.max(5, maxT - minT)) * pw;
      const yOf = c => pad.t + ph - ((c - minC) / Math.max(500, maxC - minC)) * ph;

      let bestIdx = -1;
      let bestDist = 30;
      sec.rows.forEach((r, idx) => {
        const d = Math.hypot(xOf(r.temp) - pt.x, yOf(r.curr) - pt.y);
        if (d < bestDist) {
          bestDist = d;
          bestIdx = idx;
        }
      });

      if (bestIdx >= 0) {
        chgDraggingIdx = bestIdx;
        isPanning = false;
        chgSelectRow(bestIdx);
        e.preventDefault();
      } else if (chgZoomScale > 1.001) {
        isPanning = true;
        panStartPt = pt;
        panStartCenterT = (minT + maxT) / 2;
        panStartCenterC = (minC + maxC) / 2;
        e.preventDefault();
      }
    }
  });

  svg.addEventListener('pointermove', (e) => {
    if (!activePointers.has(e.pointerId) || !chgChartBounds) return;
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });

    if (activePointers.size === 2 && pinchStartDist > 10) {
      const pts = Array.from(activePointers.values());
      const dist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
      const midSvg = clientToSvg((pts[0].x + pts[1].x) / 2, (pts[0].y + pts[1].y) / 2);
      const { pad, pw, ph, minT, maxT, minC, maxC } = chgChartBounds;
      const anchorT = minT + Math.max(0, Math.min(1, (midSvg.x - pad.l) / pw)) * (maxT - minT);
      const anchorC = minC + Math.max(0, Math.min(1, (pad.t + ph - midSvg.y) / ph)) * (maxC - minC);
      const targetScale = Math.max(1, Math.min(5, pinchStartScale * (dist / pinchStartDist)));
      chgZoomChart(targetScale / chgZoomScale, anchorT, anchorC);
      return;
    }

    if (chgDraggingIdx >= 0) {
      const sec = chgGetActiveSection();
      if (!sec || !sec.rows[chgDraggingIdx]) return;
      const pt = clientToSvg(e.clientX, e.clientY);
      const { pad, pw, ph, minT, maxT, minC, maxC } = chgChartBounds;
      const ratioX = Math.max(0, Math.min(1, (pt.x - pad.l) / pw));
      const ratioY = Math.max(0, Math.min(1, (pad.t + ph - pt.y) / ph));
      const newT = Math.max(100, Math.min(800, Math.round((minT + ratioX * (maxT - minT)) / 10) * 10));
      const newC = Math.max(100, Math.min(12000, Math.round((minC + ratioY * (maxC - minC)) / 100) * 100));

      sec.rows[chgDraggingIdx].temp = newT;
      sec.rows[chgDraggingIdx].curr = newC;
      const elT = $(`chg_in_temp_${chgDraggingIdx}`);
      const elC = $(`chg_in_curr_${chgDraggingIdx}`);
      if (elT) elT.value = Math.round(newT / 10);
      if (elC) elC.value = newC;
      chgMarkDirty(true);
      chgRenderChart();
    } else if (isPanning && panStartPt) {
      const pt = clientToSvg(e.clientX, e.clientY);
      const { pw, ph, minT, maxT, minC, maxC } = chgChartBounds;
      const dT = ((pt.x - panStartPt.x) / pw) * (maxT - minT);
      const dC = ((pt.y - panStartPt.y) / ph) * (maxC - minC);
      chgZoomCenterT = panStartCenterT - dT;
      chgZoomCenterC = panStartCenterC + dC;
      chgRenderChart();
    }
  });

  const endPointer = (e) => {
    activePointers.delete(e.pointerId);
    if (activePointers.size < 2) pinchStartDist = 0;
    if (activePointers.size === 0) {
      if (chgDraggingIdx >= 0) chgSnapshotCurveBase(true);
      chgDraggingIdx = -1;
      isPanning = false;
    }
  };
  svg.addEventListener('pointerup', endPointer);
  svg.addEventListener('pointercancel', endPointer);
}

function chgSortActiveRows() {
  const sec = chgGetActiveSection();
  if (!sec || sec.rows.length <= 1) return;
  sec.rows.sort((a, b) => a.temp - b.temp);
  chgMarkDirty(true);
  chgRenderChart();
  chgRenderNodePanel();
  toast('已按温度升序排列');
}

function chgRenderNodePanel() {
  const panel = $('chgNodePanel');
  if (!panel) return;
  const sec = chgGetActiveSection();
  if (!sec) {
    panel.innerHTML = '';
    return;
  }

  const isCpProto = (sec.name === 'SVOOC' || sec.name === 'VOOC' || sec.name === 'PPS' || sec.name === 'UFCS');
  panel.innerHTML = `
    <div class="node-panel-head">
      <span>${sec.name} 温控列表 (${sec.rows.length} 档)</span>
      <div style="display:flex;gap:6px;">
        <button class="sm" onclick="chgSortActiveRows()">排序</button>
        <button class="sm tonal-primary" onclick="chgAddProtoRow()">+ 加一档</button>
      </div>
    </div>
    <div class="chg-lvl-hdr">
      <span>#</span>
      <span>温度 (℃)</span>
      <span>${isCpProto ? '输入限流 (mA)' : '限流 (mA)'}</span>
      <span>滞回</span>
      <span></span>
    </div>
    <div>
      ${sec.rows.map((r, idx) => `
        <div class="chg-lvl-row ${idx === chgSelectedIdx ? 'active-lvl' : ''}" onclick="chgSelectRow(${idx})">
          <div class="chg-idx">${idx + 1}</div>
          <div class="stepper">
            <button class="step-btn" onclick="event.stopPropagation();chgStepRow(${idx},'temp',-10)">-</button>
            <input class="step-in" id="chg_in_temp_${idx}" type="number" step="1" min="10" max="80" value="${Math.round(r.temp / 10)}" oninput="chgUpdateRow(${idx},'temp',this.value)" onchange="chgCommitRow(${idx},'temp',this)">
            <button class="step-btn" onclick="event.stopPropagation();chgStepRow(${idx},'temp',10)">+</button>
          </div>
          <div class="stepper">
            <button class="step-btn" onclick="event.stopPropagation();chgStepRow(${idx},'curr',-500)">-</button>
            <input class="step-in" id="chg_in_curr_${idx}" type="number" step="100" min="100" max="12000" value="${r.curr}" oninput="chgUpdateRow(${idx},'curr',this.value)" onchange="chgCommitRow(${idx},'curr',this)">
            <button class="step-btn" onclick="event.stopPropagation();chgStepRow(${idx},'curr',500)">+</button>
          </div>
          <input class="chg-hyst-in" id="chg_in_hyst_${idx}" type="number" step="1" min="0" max="150" value="${r.hyst}" oninput="chgUpdateRow(${idx},'hyst',this.value)" onchange="chgCommitRow(${idx},'hyst',this)" title="滞回 (0.1℃)">
          <button class="chg-del-btn" onclick="event.stopPropagation();chgDelProtoRow(${idx})" title="删除该档">
            <svg viewBox="0 0 24 24"><path d="M19 6.41L17.59 5 12 10.59 6.41 5 5 6.41 10.59 12 5 17.59 6.41 19 12 13.41 17.59 19 19 17.59 13.41 12z"/></svg>
          </button>
        </div>
      `).join('')}
    </div>
  `;
}

function chgStepRow(idx, field, delta) {
  const sec = chgGetActiveSection();
  if (!sec || !sec.rows[idx]) return;
  chgSelectedIdx = idx;
  if (field === 'temp') {
    sec.rows[idx].temp = Math.max(100, Math.min(800, sec.rows[idx].temp + delta));
    const el = $(`chg_in_temp_${idx}`);
    if (el) el.value = Math.round(sec.rows[idx].temp / 10);
  } else if (field === 'curr') {
    sec.rows[idx].curr = Math.max(100, Math.min(12000, sec.rows[idx].curr + delta));
    const el = $(`chg_in_curr_${idx}`);
    if (el) el.value = sec.rows[idx].curr;
  }
  chgMarkDirty(true);
  chgRenderChart();
}

function chgUpdateRow(idx, field, raw) {
  const sec = chgGetActiveSection();
  if (!sec || !sec.rows[idx]) return;
  const trimmed = String(raw).trim();
  if (trimmed === '' || trimmed === '-' || trimmed === '.') return;
  const val = Number(trimmed);
  if (!Number.isFinite(val)) return;
  if (field === 'temp') {
    sec.rows[idx].temp = Math.max(100, Math.min(800, Math.round(val) * 10));
  } else if (field === 'curr') {
    sec.rows[idx].curr = Math.max(100, Math.min(12000, Math.round(val)));
  } else if (field === 'hyst') {
    sec.rows[idx].hyst = Math.max(0, Math.min(150, Math.round(val)));
  }
  chgMarkDirty(true);
  chgSnapshotCurveBase(true);
  chgRenderChart();
}

function chgCommitRow(idx, field, inputEl) {
  const sec = chgGetActiveSection();
  if (!sec || !sec.rows[idx] || !inputEl) return;
  if (field === 'temp') inputEl.value = Math.round(sec.rows[idx].temp / 10);
  else if (field === 'curr') inputEl.value = sec.rows[idx].curr;
  else if (field === 'hyst') inputEl.value = sec.rows[idx].hyst;
}

function chgAddProtoRow() {
  const sec = chgGetActiveSection();
  if (!sec) return;
  const last = sec.rows[sec.rows.length - 1] || { temp: 380, curr: 3000, hyst: 4 };
  sec.rows.push({ temp: Math.min(800, last.temp + 10), curr: Math.max(500, last.curr - 500), hyst: last.hyst });
  chgSelectedIdx = sec.rows.length - 1;
  chgMarkDirty(true);
  chgSnapshotCurveBase(true);
  chgRenderProtoBar();
  chgRenderChart();
  chgRenderNodePanel();
}

function chgDelProtoRow(idx) {
  const sec = chgGetActiveSection();
  if (!sec || sec.rows.length <= 1) {
    toast('至少保留 1 个温控档位');
    return;
  }
  sec.rows.splice(idx, 1);
  if (chgSelectedIdx >= sec.rows.length) chgSelectedIdx = sec.rows.length - 1;
  chgMarkDirty(true);
  chgSnapshotCurveBase(true);
  chgRenderProtoBar();
  chgRenderChart();
  chgRenderNodePanel();
}

let chgCurveBaseMap = {};
let chgFactoryCache = {};

function chgParseSectionsOnly(text) {
  const lines = text.replace(/\r\n/g, '\n').split('\n');
  const map = {};
  let cur = null;
  for (const line of lines) {
    const t = line.trim();
    if (t.endsWith('_THERMAL_CONTROL_START')) {
      cur = { name: t.replace('_THERMAL_CONTROL_START', ''), rows: [] };
    } else if (t.endsWith('_THERMAL_CONTROL_END') && cur) {
      map[cur.name] = cur.rows;
      cur = null;
    } else if (cur && /^\d+\s*,\s*\d+\s*,\s*\d+$/.test(t)) {
      const p = t.split(',').map(x => Number(x.trim()));
      cur.rows.push({ temp: p[0], curr: p[1], hyst: p[2] });
    }
  }
  return map;
}

async function chgEnsureFactoryCache(name) {
  if (chgFactoryCache[name]) return chgFactoryCache[name];
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" read "${name}" "factory"`);
    const nl = out.indexOf('\n');
    const body = nl >= 0 ? out.slice(nl + 1) : out;
    chgFactoryCache[name] = chgParseSectionsOnly(body);
  } catch (_) {
    chgFactoryCache[name] = {};
  }
  return chgFactoryCache[name];
}

function chgCanUseFactoryBase(curRows, facRows) {
  return !!(curRows && facRows && curRows.length === facRows.length && curRows.length >= 3);
}

function chgScaleFactoryBase(curRows, facRows) {
  const n = curRows.length;
  const facHead = facRows[0].curr;
  const facTail = facRows[n - 1].curr;
  const facSpan = facHead - facTail;
  const curHead = curRows[0].curr;
  const curTail = curRows[n - 1].curr;
  const curSpan = curHead - curTail;
  if (facSpan === 0 || (facHead === curHead && facTail === curTail)) {
    return facRows.map(r => ({ temp: r.temp, curr: r.curr, hyst: r.hyst }));
  }
  return facRows.map((r, i) => {
    if (i === 0) return { temp: curRows[0].temp, curr: curHead, hyst: curRows[0].hyst };
    if (i === n - 1) return { temp: curRows[n - 1].temp, curr: curTail, hyst: curRows[n - 1].hyst };
    const ratio = (r.curr - facTail) / facSpan;
    const scaled = Math.round((curTail + ratio * curSpan) / 10) * 10;
    return { temp: curRows[i].temp, curr: scaled, hyst: curRows[i].hyst };
  });
}

function chgEstimateCurvature(curRows, baseRows) {
  if (!curRows || !baseRows || curRows.length !== baseRows.length || curRows.length < 3) return 0;
  const n = curRows.length;
  const headC = baseRows[0].curr;
  const tailC = baseRows[n - 1].curr;
  const span = headC - tailC;
  if (span === 0) return 0;
  let allSame = true;
  const vals = [];
  for (let i = 1; i < n - 1; i++) {
    if (Math.abs(curRows[i].curr - baseRows[i].curr) > 5) allSame = false;
    const yf = (baseRows[i].curr - tailC) / span;
    const yc = (curRows[i].curr - tailC) / span;
    if (yf > 0.02 && yf < 0.98 && yc > 0.005 && yc < 0.995) {
      const gamma = Math.log(yc) / Math.log(yf);
      if (Number.isFinite(gamma) && gamma > 0) {
        vals.push(-50 * Math.log2(gamma));
      }
    }
  }
  if (allSame || !vals.length) return 0;
  const avg = vals.reduce((a, b) => a + b, 0) / vals.length;
  return Math.max(-100, Math.min(100, Math.round(avg / 5) * 5));
}

function chgSetCurveSliderUi(v) {
  const sl = $('chgCurveSlider');
  if (sl) sl.value = v;
  const lbl = $('chgCurveValLabel');
  if (lbl) {
    lbl.textContent = v === 0 ? '0% (基准)' : (v > 0 ? `+${v}% (外凸提速)` : `${v}% (内凹低温)`);
  }
}

function chgSyncCurveSliderFromActive() {
  const sec = chgGetActiveSection();
  if (!sec) {
    chgSetCurveSliderUi(0);
    return;
  }
  const baseRows = chgCurveBaseMap[sec.name];
  const v = chgEstimateCurvature(sec.rows, baseRows);
  chgSetCurveSliderUi(v);
}

function chgSnapshotCurveBase(resetSlider = true, preferFactory = false) {
  const facMap = preferFactory ? (chgFactoryCache[chgCurrentFile] || {}) : {};
  chgCurveBaseMap = {};
  for (const sec of chgParsedSections) {
    const facRows = facMap[sec.name];
    if (preferFactory && chgCanUseFactoryBase(sec.rows, facRows)) {
      chgCurveBaseMap[sec.name] = chgScaleFactoryBase(sec.rows, facRows);
    } else {
      chgCurveBaseMap[sec.name] = sec.rows.map(r => ({ temp: r.temp, curr: r.curr, hyst: r.hyst }));
    }
  }
  if (resetSlider) {
    chgSetCurveSliderUi(0);
  } else {
    chgSyncCurveSliderFromActive();
  }
}

function chgApplyCurvatureToSection(sec, baseRows, v) {
  if (!sec || !baseRows) return;
  if (baseRows.length < 3 || v === 0) {
    sec.rows = baseRows.map(r => ({ temp: r.temp, curr: r.curr, hyst: r.hyst }));
    return;
  }
  const head = baseRows[0];
  const tail = baseRows[baseRows.length - 1];
  const span = head.curr - tail.curr;
  if (span === 0) {
    sec.rows = baseRows.map(r => ({ temp: r.temp, curr: r.curr, hyst: r.hyst }));
    return;
  }
  const gamma = Math.pow(2, -v / 50);
  const minC = Math.min(head.curr, tail.curr);
  const maxC = Math.max(head.curr, tail.curr);
  sec.rows = baseRows.map((r, i) => {
    if (i === 0 || i === baseRows.length - 1) {
      return { temp: r.temp, curr: r.curr, hyst: r.hyst };
    }
    const y = Math.max(0, Math.min(1, (r.curr - tail.curr) / span));
    const yNew = Math.pow(y, gamma);
    const newCurr = Math.max(minC, Math.min(maxC, Math.round((tail.curr + yNew * span) / 10) * 10));
    return { temp: r.temp, curr: newCurr, hyst: r.hyst };
  });
}

function chgOnCurveSlider(val) {
  const v = Number(val) || 0;
  chgSetCurveSliderUi(v);
  const allProto = $('chgCurveAllProto') ? $('chgCurveAllProto').checked : false;
  const targets = allProto ? chgParsedSections : [chgGetActiveSection()].filter(Boolean);
  for (const sec of targets) {
    chgApplyCurvatureToSection(sec, chgCurveBaseMap[sec.name], v);
  }
  chgMarkDirty(true);
  chgRenderChart();
  chgRenderNodePanel();
}

function chgOnCurveScopeChange() {
  const allProto = $('chgCurveAllProto') ? $('chgCurveAllProto').checked : false;
  const sl = $('chgCurveSlider');
  const v = sl ? Number(sl.value) || 0 : 0;
  if (allProto && v !== 0) {
    chgOnCurveSlider(v);
  }
}

function chgSyncRawFromUi(silent = false) {
  const ed = $('chgRawEditor');
  if (!ed) return;
  ed.value = chgSerializeVisualToText();
  const title = $('chgRawCardTitle');
  if (title) title.textContent = `充电曲线源码编辑 (${chgCurrentFile})`;
  if (!silent) toast('已从充电曲线同步源码');
}

function chgApplyRawToUi() {
  const ed = $('chgRawEditor');
  if (!ed) return;
  chgParseConfigText(ed.value);
  chgSnapshotCurveBase(false, true);
  chgRenderProtoBar();
  chgRenderChart();
  chgRenderNodePanel();
  chgMarkDirty(true);
  toast('已将源码应用至充电曲线界面');
}

function chgUpdateSourceBtns() {
  const c = $('chgBtnSrcCurrent');
  const f = $('chgBtnSrcFactory');
  const isLiveCustom = chgSourceType === 'custom';
  if (c) {
    c.classList.toggle('active', chgSourceMode === 'current');
    c.classList.toggle('live-on', isLiveCustom);
  }
  if (f) {
    f.classList.toggle('active', chgSourceMode === 'factory');
    f.classList.toggle('live-on', !isLiveCustom);
  }
}

async function chgReloadSource(mode) {
  if (mode === chgSourceMode && !chgIsDirty) return;
  if (chgIsDirty && !(await uiConfirm('当前有未保存的修改，切换配置源将丢失修改，确定切换吗？', '放弃修改'))) {
    return;
  }
  await chgLoadFile(chgCurrentFile, mode);
  toast(mode === 'factory' ? '已载入原厂基准配置（保存后将覆盖自定义）' : '已切换至当前自定义配置');
}

async function chgLoadFile(name, mode = chgSourceMode) {
  chgCurrentFile = name || 'charging_hyper_mode_config.txt';
  chgSourceMode = mode === 'factory' ? 'factory' : 'current';
  chgUpdateSourceBtns();
  const isHyper = chgCurrentFile === 'charging_hyper_mode_config.txt';
  if ($('chgModeSlider')) $('chgModeSlider').setAttribute('data-mode', isHyper ? 'hyper' : 'default');
  if ($('chgTabHyper')) $('chgTabHyper').classList.toggle('active', isHyper);
  if ($('chgTabDefault')) $('chgTabDefault').classList.toggle('active', !isHyper);
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" read "${chgCurrentFile}" "${chgSourceMode}"`);
    const firstNl = out.indexOf('\n');
    const head = firstNl >= 0 ? out.slice(0, firstNl).trim() : '';
    const body = firstNl >= 0 ? out.slice(firstNl + 1) : out;
    if (head === 'SOURCE:factory') chgSourceType = 'factory';
    else if (head === 'SOURCE:custom') chgSourceType = 'custom';
    else chgSourceType = 'official';
    chgMarkDirty(false);
    chgParseConfigText(body);
    if (!chgActiveProto || !chgParsedSections.some(s => s.name === chgActiveProto)) {
      const svSec = chgParsedSections.find(s => s.name === 'SVOOC') || chgParsedSections[0];
      if (svSec) chgActiveProto = svSec.name;
    }
    const ed = $('chgRawEditor');
    if (ed) ed.value = body;
    const title = $('chgRawCardTitle');
    if (title) title.textContent = `充电曲线源码编辑 (${chgCurrentFile})`;

    if (chgSourceMode === 'factory' || chgSourceType === 'official') {
      chgFactoryCache[name] = chgParseSectionsOnly(body);
      chgSnapshotCurveBase(false, true);
      chgRenderProtoBar();
      chgRenderChart();
      chgRenderNodePanel();
    } else {
      chgSnapshotCurveBase(false, !!chgFactoryCache[name]);
      chgRenderProtoBar();
      chgRenderChart();
      chgRenderNodePanel();
      if (!chgFactoryCache[name]) {
        chgEnsureFactoryCache(name).then(() => {
          if (chgCurrentFile === name && !chgIsDirty) {
            chgSnapshotCurveBase(false, true);
          }
        });
      }
    }
  } catch (e) {
    toast('充电配置读取失败: ' + e.message);
  }
}

async function chgSwitchFile(name) {
  if (name === chgCurrentFile) return;
  if (chgIsDirty && !(await uiConfirm('当前有未保存的修改，切换模式将丢失修改，确定切换吗？', '放弃修改'))) {
    return;
  }
  chgLoadFile(name, chgSourceMode);
}

async function chgDoInject() {
  if (chgIsBusy) return;
  chgSetBusy(true);
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" inject`);
    toast(out.trim() || '注入成功');
    await chgRefreshStatus();
  } catch (e) {
    toast('注入失败: ' + e.message);
  } finally {
    chgSetBusy(false);
  }
}

async function chgToggleEnable(checked) {
  if (chgIsBusy) return;
  chgSetBusy(true);
  try {
    const cmd = checked ? 'enable' : 'disable';
    const out = await chgKsuExec(`sh "${CHG_CTL}" ${cmd}`);
    toast(checked ? '已开启并注入充电曲线 Hook' : '已关闭注入并重载充电服务');
    if (out && out.includes('ERR:')) toast(out.trim());
  } catch (e) {
    toast((checked ? '开启注入失败: ' : '关闭注入失败: ') + e.message);
  } finally {
    chgSetBusy(false);
    await chgRefreshStatus();
  }
}

async function mtkChgToggle(checked) {
  if (chgIsBusy) return;
  chgSetBusy(true);
  try {
    const cmd = checked ? 'mtk_disable' : 'mtk_enable';
    const out = await chgKsuExec(`sh "${CHG_CTL}" ${cmd}`);
    if (out && out.includes('ERR:')) {
      toast(out.trim());
    } else {
      toast(checked ? '已劫持 thermal_core 并关闭 MTK 充电温控' : '已恢复 MTK 原厂充电温控');
    }
  } catch (e) {
    toast((checked ? '关闭 MTK 充电温控失败: ' : '恢复 MTK 充电温控失败: ') + e.message);
  } finally {
    chgSetBusy(false);
    await chgRefreshStatus();
  }
}

async function votableToggleCooldown(checked) {
  if (chgIsBusy) return;
  chgSetBusy(true);
  try {
    const cmd = checked ? 'votable_cooldown_off' : 'votable_cooldown_on';
    const out = await chgKsuExec(`sh "${CHG_CTL}" ${cmd}`);
    if (out && out.includes('ERR:')) {
      toast(out.trim());
    } else {
      toast(checked ? '已强锁 COOL_DOWN 投票器为 0' : '已解除 COOL_DOWN 投票器强锁');
    }
  } catch (e) {
    toast('操作失败: ' + e.message);
  } finally {
    chgSetBusy(false);
    await chgRefreshStatus();
  }
}

async function votableApplyCurr() {
  if (chgIsBusy) return;
  const vname = $('votableCurrSelect')?.value || 'VOOC_CURR';
  const vval = parseInt($('votableCurrInput')?.value, 10);
  if (isNaN(vval) || vval < 100 || vval > 20000) {
    toast('请输入有效的电流值 (100~20000 mA)');
    return;
  }
  chgSetBusy(true);
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" votable_curr_set "${vname}" "${vval}"`);
    toast(out.includes('ERR:') ? out.trim() : `已强控 ${vname} = ${vval}`);
  } catch (e) {
    toast('强控失败: ' + e.message);
  } finally {
    chgSetBusy(false);
    await chgRefreshStatus();
  }
}

async function votableClearCurr() {
  if (chgIsBusy) return;
  chgSetBusy(true);
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" votable_curr_off`);
    toast(out.includes('ERR:') ? out.trim() : '已解除电流投票强控');
  } catch (e) {
    toast('解除失败: ' + e.message);
  } finally {
    chgSetBusy(false);
    await chgRefreshStatus();
  }
}

let _svTuneUserEditing = false;

/* 内核侧这 5 个参数统一以 0.1 单位整数存储（15 = 1.5°C / 1.5°C·min⁻¹）。
   显示与保存都必须无损往返，禁止再出现 round(x/10) + max(1,·) 这类有损取整，
   否则 4(0.4°C) 会被显示成 1 并回写成 10，造成静默漂移。 */
function svDeciToStr(deci) {
  const n = Number(deci);
  if (!Number.isFinite(n)) return '';
  return String(Math.round(n) / 10);
}

/* 读取 input 并转成 0.1 单位整数；空值/非法值返回 NaN 交给上层提示，绝不静默替换默认值 */
function svReadDeci(id, fallback) {
  const raw = $(id)?.value;
  if (raw === undefined || raw === null || String(raw).trim() === '') {
    return (fallback === undefined) ? NaN : fallback;
  }
  const n = parseFloat(raw);
  if (!Number.isFinite(n)) return (fallback === undefined) ? NaN : fallback;
  return Math.round(n * 10);
}

function updateRangeGuide(guideId, val, minVal, midVal, maxVal, labels) {
  const guide = $(guideId);
  if (!guide || !Number.isFinite(val)) return;
  const span = Math.max(maxVal - minVal, 0.001);
  const midPct = Math.max(5, Math.min(95, ((midVal - minVal) / span) * 100));
  const curPct = Math.max(0, Math.min(100, ((val - minVal) / span) * 100));
  const relaxDir = guide.dataset.relaxDir === 'left' ? 'left' : 'right';
  const diff = val - midVal;

  let state = 'neutral';
  if (Math.abs(diff) >= 0.001) {
    const isRelax = (relaxDir === 'right' && diff > 0) || (relaxDir === 'left' && diff < 0);
    state = isRelax ? 'relax' : 'cool';
  }
  guide.dataset.state = state;

  const midEl = guide.querySelector('.offset-guide-mid');
  if (midEl) midEl.style.left = `${midPct.toFixed(1)}%`;

  const bar = guide.querySelector('.offset-guide-bar');
  if (bar) {
    bar.style.background = relaxDir === 'left'
      ? `linear-gradient(90deg, var(--guide-relax-soft) 0%, var(--md-surface-container-highest) ${midPct.toFixed(1)}%, var(--guide-cool-soft) 100%)`
      : `linear-gradient(90deg, var(--guide-cool-soft) 0%, var(--md-surface-container-highest) ${midPct.toFixed(1)}%, var(--guide-relax-soft) 100%)`;
  }

  const fill = guide.querySelector('.offset-guide-fill');
  if (fill) {
    if (curPct > midPct) {
      fill.style.left = `${midPct.toFixed(1)}%`;
      fill.style.width = `${(curPct - midPct).toFixed(1)}%`;
    } else if (curPct < midPct) {
      fill.style.left = `${curPct.toFixed(1)}%`;
      fill.style.width = `${(midPct - curPct).toFixed(1)}%`;
    } else {
      fill.style.left = `${midPct.toFixed(1)}%`;
      fill.style.width = '0%';
    }
  }

  const leftEl = guide.querySelector('.offset-guide-left');
  const rightEl = guide.querySelector('.offset-guide-right');
  if (leftEl) leftEl.classList.toggle('is-active', diff < -0.001);
  if (rightEl) rightEl.classList.toggle('is-active', diff > 0.001);

  const stateEl = guide.querySelector('.offset-guide-state');
  if (stateEl) {
    if (labels && labels.custom) stateEl.textContent = labels.custom;
    else if (state === 'cool') stateEl.textContent = (labels && labels.cool) || '当前：保守';
    else if (state === 'relax') stateEl.textContent = (labels && labels.relax) || '当前：激进';
    else stateEl.textContent = (labels && labels.neutral) || '均衡';
  }
}

function svUpdateSliderHints() {
  const tgt = parseFloat($('svTargetTempInput')?.value);
  updateRangeGuide('svTargetTempGuide', tgt, 35, 43, 47, {
    cool: '当前：保守',
    relax: '当前：激进 (>43°C)',
    neutral: '均衡 (43°C)'
  });

  const safe = parseFloat($('svSafeTempInput')?.value);
  updateRangeGuide('svSafeTempGuide', safe, 35, 48, 52, {
    cool: '当前：保守',
    relax: '当前：激进 (>48°C)',
    neutral: '均衡 (48°C)'
  });

  const batt = parseFloat($('svBattTempInput')?.value);
  updateRangeGuide('svBattTempGuide', batt, 38, 48, 52, {
    cool: '当前：保守',
    relax: '当前：激进 (>48°C)',
    neutral: '均衡 (48°C)'
  });

  const cool = parseFloat($('svCoolHystInput')?.value);
  updateRangeGuide('svCoolHystGuide', cool, 0, 1.5, 5, {
    cool: '当前：保守 (>1.5°C)',
    relax: cool <= 0 ? '当前：已关闭' : '当前：激进',
    neutral: '均衡 (1.5°C)'
  });

  const soc = parseFloat($('svStopSocInput')?.value);
  updateRangeGuide('svStopSocGuide', soc, 50, 70, 80, {
    cool: '当前：保守',
    relax: '当前：激进 (>70%)',
    neutral: '均衡 (70%)'
  });
}

function svSyncCutoffSlider(sliderId, inputId, val, fromSlider) {
  _svTuneUserEditing = true;
  const sl = $(sliderId);
  const inp = $(inputId);
  if (fromSlider) {
    if (inp) inp.value = String(val);
  } else {
    const n = parseFloat(val);
    if (sl && Number.isFinite(n)) {
      const mn = parseFloat(sl.min);
      const mx = parseFloat(sl.max);
      /* 仅将滑块视觉位置贴边，绝不截断或拦截输入框中超出滑块范围的合法数值 */
      sl.value = String(Math.max(mn, Math.min(mx, n)));
    }
  }
  svUpdateSliderHints();
  chgMarkPending();
}

function svSetCtrlMode(mode, userAction) {
  // HIDE_PROBE_MODE: 探进模式(0)已隐藏，任何入口一律锁定 FAS(1)
  const m = 1;
  const sel = $('svCtrlModeSelect');
  if (sel) sel.value = String(m);
  const btnFas = $('svBtnModeFas');
  const btnCurve = $('svBtnModeCurve');
  if (btnFas) btnFas.classList.toggle('active', m === 1);
  if (btnCurve) btnCurve.classList.toggle('active', m === 0);
  const fasBox = $('svFasBox');
  const probeBox = $('svProbeBox');
  if (fasBox) fasBox.style.display = m === 1 ? 'flex' : 'none';
  if (probeBox) probeBox.style.display = m === 0 ? 'flex' : 'none';
  if (userAction) {
    _svTuneUserEditing = true;
    chgImmediateSwitchApply();
  }
}

function svOnModeChange() {
  const sel = $('svCtrlModeSelect');
  svSetCtrlMode(sel ? sel.value : 1, false);
}

function svSetPidProfile(prof, userAction) {
  const p = Math.max(0, Math.min(2, Number(prof) || 0));
  const inp = $('svPidProfileSelect');
  if (inp) inp.value = String(p);
  for (let i = 0; i <= 2; i++) {
    const b = $('svBtnProf' + i);
    if (b) b.classList.toggle('active', i === p);
  }
  if (userAction) {
    _svTuneUserEditing = true;
    chgMarkPending();
  }
}

const SV_PROTO_SHORT_LABELS = ['协议: 原厂', '禁用 UFCS', '仅 SVOOC', '仅 PPS', '仅 UFCS'];

function svToggleProtoMenu(ev) {
  if (ev) ev.stopPropagation();
  const dd = $('svProtoDd');
  if (dd) dd.classList.toggle('open');
}

document.addEventListener('click', (ev) => {
  const dd = $('svProtoDd');
  if (dd && dd.classList.contains('open') && !dd.contains(ev.target)) {
    dd.classList.remove('open');
  }
});

function svSetProtoMode(mode, userAction) {
  const m = Math.max(0, Math.min(4, Number(mode) || 0));
  const inp = $('svProtoModeSelect');
  if (inp) inp.value = String(m);
  for (let i = 0; i <= 4; i++) {
    const b = $('svBtnProto' + i);
    if (b) b.classList.toggle('active', i === m);
  }
  const lbl = $('svProtoDdLabel');
  if (lbl) lbl.textContent = SV_PROTO_SHORT_LABELS[m] || '协议: 原厂';
  const btn = $('svProtoDdBtn');
  if (btn) btn.classList.toggle('is-custom', m !== 0);
  const dd = $('svProtoDd');
  if (dd) dd.classList.remove('open');
  if (userAction) {
    _svTuneUserEditing = true;
    chgMarkPending();
  }
}

async function svoocTuneToggle(checked) {
  await svoocTuneApply(checked ? 1 : 0);
}

async function svoocTuneApplyCore(forceEnable, silent) {
  const sw = $('svoocTuneSwitch');
  const en = (typeof forceEnable === 'number') ? forceEnable : (sw && sw.checked ? 1 : 0);
  const steps = ($('svStepsInput')?.value || '').trim();
  const hold = parseInt($('svHoldInput')?.value, 10);
  const hyst = svReadDeci('svHystInput');
  const slope = svReadDeci('svSlopeInput');
  const safeT = svReadDeci('svSafeTempInput');
  const battT = svReadDeci('svBattTempInput');
  const coolHyst = $('svCoolHystInput') ? svReadDeci('svCoolHystInput') : 10;
  const stopSoc = parseInt($('svStopSocInput')?.value, 10);
  // 保留既有 AP_MAX_TEMP（默认 78.0°C = 780），避免在 WebUI 保存其他参数时静默覆写用户手改值
  const apMax = (chgLastStatus && chgLastStatus.sv_ap !== undefined && Number.isFinite(Number(chgLastStatus.sv_ap)))
    ? Number(chgLastStatus.sv_ap)
    : 780;
  const bypassLed = $('svBypassLedSwitch')?.checked ? 1 : 0;
  const bypassSmart = $('svBypassSmartSwitch') ? ($('svBypassSmartSwitch').checked ? 1 : 0) : 1;
  const bypassFull = 0;
  const debugLog = $('svDebugLogSwitch') ? ($('svDebugLogSwitch').checked ? 1 : 0) : 0;
  const fasLog = $('svFasLogSwitch') ? ($('svFasLogSwitch').checked ? 1 : 0) : 0;
  const relaxCurMax = 1;
  const ctrlMode = 1; // HIDE_PROBE_MODE: 部署恒为 FAS
  const targetT = $('svTargetTempInput') ? svReadDeci('svTargetTempInput') : 440;
  const pidProf = $('svPidProfileSelect') ? parseInt($('svPidProfileSelect').value, 10) : 2;
  const protoMode = $('svProtoModeSelect') ? parseInt($('svProtoModeSelect').value, 10) : 0;

  if (!/^[0-9:,]+$/.test(steps)) {
    throw new Error('阶梯格式错误（壳温单位 0.1°C），示例: 405:22,415:18,425:15,435:12');
  }
  if ([hold, hyst, slope, safeT, battT, coolHyst, stopSoc, apMax, targetT, pidProf, protoMode].some(v => !Number.isFinite(v))) {
    throw new Error('请填写完整的安全截止参数');
  }
  // 前端不做滑块区间拦截，允许直接输入超出滑块范围的合法数值；仅校验非负与枚举合法性
  const svRangeErrs = [];
  if ([hold, hyst, slope, safeT, battT, coolHyst, targetT].some(v => v < 0)) svRangeErrs.push('温度与滞回参数不能为负数');
  if (pidProf < 0 || pidProf > 2) svRangeErrs.push(`闭环阻尼档位非法 (${pidProf})`);
  if (protoMode < 0 || protoMode > 4) svRangeErrs.push(`快充协议模式非法 (${protoMode})`);
  if (stopSoc < 1 || stopSoc > 80) svRangeErrs.push(`高电量退回需在 1~80% (当前 ${stopSoc})`);
  if (svRangeErrs.length) {
    throw new Error(svRangeErrs.join('；'));
  }
  const out = await chgKsuExec(
    `sh "${CHG_CTL}" svooc_tune_apply ${en} "${steps}" ${hold} ${hyst} ${slope} ${safeT} ${battT} ${stopSoc} ${apMax} ${bypassLed} ${bypassSmart} ${bypassFull} ${coolHyst} ${ctrlMode} ${targetT} ${pidProf} ${protoMode} ${debugLog} ${relaxCurMax} ${fasLog}`
  );
  _svTuneUserEditing = false;
  if (out && out.includes('ERR:')) {
    throw new Error(out.trim());
  }
  if (!silent) {
    const modeLabel = ctrlMode === 1 ? `FAS闭环(目标=${svDeciToStr(targetT)}°C)` : '曲线直控';
    const protoNames = ['原厂', '禁用UFCS', '仅SVOOC', '仅PPS', '仅UFCS'];
    const protoTag = protoMode > 0 ? `, 协议=${protoNames[protoMode] || protoMode}` : '';
    toast(`SVOOC 内核控温已热加载 (启用=${en}, 模式=${modeLabel}${protoTag})`);
  }
}

async function svoocTuneApply(forceEnable) {
  if (chgIsBusy) return;
  chgSetBusy(true);
  try {
    await svoocTuneApplyCore(forceEnable, false);
  } catch (e) {
    toast('热加载失败: ' + e.message);
  } finally {
    chgSetBusy(false);
    await chgRefreshStatus();
  }
}

let _otherFpsgoTempSupported = false;

async function otherRefreshStatus() {
  chgRefreshStatus();
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" other_status`);
    const s = JSON.parse(out.trim());
    _otherFpsgoTempSupported = !!s.fpsgo_temp_supported;

    const clBadge = $('cpulimitBadge');
    const clSub = $('cpulimitSub');
    const clSw = $('otherCpulimitSwitch');
    if (clSw) clSw.checked = !!s.cpulimit_disabled;
    if (clBadge) {
      clBadge.textContent = s.cpulimit_disabled ? '已关闭限频' : '原厂启用';
      clBadge.style.backgroundColor = s.cpulimit_disabled ? 'var(--md-primary-container)' : 'var(--md-surface-container-highest)';
      clBadge.style.color = s.cpulimit_disabled ? 'var(--md-on-primary-container)' : 'var(--md-on-surface-variant)';
    }
    if (clSub) {
      const pText = s.cpulimit_prop ? s.cpulimit_prop : '未设置';
      const nText = s.cpulimit_node_supported ? `disable_cpufreq_limit=${s.cpulimit_node_val}` : '无内核节点';
      clSub.textContent = `${nText} · prop=${pText}`;
    }

    const badge = $('fpsgoStatusBadge');
    const box = $('fpsgoTempCtrlBox');
    if (badge) {
      if (_otherFpsgoTempSupported) {
        badge.textContent = s.fpsgo_saved ? '自定义持久化中' : '内核已开放';
        badge.style.backgroundColor = s.fpsgo_saved ? 'var(--md-primary-container)' : 'var(--md-surface-container-highest)';
        badge.style.color = s.fpsgo_saved ? 'var(--md-on-primary-container)' : 'var(--md-on-surface-variant)';
      } else {
        badge.textContent = '内核未开放节点';
        badge.style.backgroundColor = 'var(--md-surface-container-highest)';
        badge.style.color = 'var(--md-on-surface-variant)';
      }
    }
    if (box) {
      box.style.opacity = _otherFpsgoTempSupported ? '1' : '0.45';
      box.style.pointerEvents = _otherFpsgoTempSupported ? '' : 'none';
      if (_otherFpsgoTempSupported) {
        if (s.thrm_temp_th >= 0 && $('inFpsgoThrm')) $('inFpsgoThrm').value = s.thrm_temp_th;
        if (s.limit_temp >= 0 && $('inFpsgoLimit')) $('inFpsgoLimit').value = s.limit_temp;
      }
    }

    const prlCard = $('fpsgoPowerRlCard');
    if (prlCard) {
      if (s.powerrl_supported) {
        prlCard.style.display = '';
        if ($('fpsgoPrlBadge')) $('fpsgoPrlBadge').textContent = s.powerrl_enable > 0 ? '限制激活' : '未激活';
        if ($('fpsgoPrlEn')) $('fpsgoPrlEn').textContent = String(s.powerrl_enable);
        if ($('fpsgoPrlCfreq')) $('fpsgoPrlCfreq').textContent = String(s.limit_cfreq);
        if ($('fpsgoPrlRfreq')) $('fpsgoPrlRfreq').textContent = String(s.limit_rfreq);
      } else {
        prlCard.style.display = 'none';
      }
    }
  } catch (e) {
    if ($('fpsgoStatusBadge')) $('fpsgoStatusBadge').textContent = '读取失败';
  }
}

async function otherToggleCpulimit(checked) {
  try {
    const cmd = checked ? 'other_cpulimit_off' : 'other_cpulimit_on';
    const out = await chgKsuExec(`sh "${CHG_CTL}" ${cmd}`);
    toast(out.includes('ERR:') ? out.trim() : (checked ? '已关闭 cpulimit 限频' : '已恢复 cpulimit 限频'));
    await otherRefreshStatus();
  } catch (e) {
    toast('操作失败: ' + e.message);
  }
}

function otherPresetFpsgo(thrm, lim) {
  if ($('inFpsgoThrm')) $('inFpsgoThrm').value = thrm;
  if ($('inFpsgoLimit')) $('inFpsgoLimit').value = lim;
  otherApplyFpsgo();
}

async function otherApplyFpsgo() {
  if (!_otherFpsgoTempSupported) {
    toast('当前内核未开放 thrm_temp_th / limit_temp 节点');
    return;
  }
  const thrm = parseInt($('inFpsgoThrm')?.value, 10);
  const lim = parseInt($('inFpsgoLimit')?.value, 10);
  if (isNaN(thrm) || isNaN(lim) || thrm < 30000 || lim < 30000) {
    toast('请输入有效的毫摄氏度阈值 (如 85000)');
    return;
  }
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" other_apply_fpsgo "${thrm}" "${lim}"`);
    toast(out.includes('ERR:') ? out.trim() : `已应用 FPSGO 温控阈值 (${thrm} / ${lim})`);
    await otherRefreshStatus();
  } catch (e) {
    toast('应用失败: ' + e.message);
  }
}

async function otherResetFpsgo() {
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" other_reset_fpsgo`);
    toast(out.trim() || '已清除 FPSGO 持久化配置');
    await otherRefreshStatus();
  } catch (e) {
    toast('清除失败: ' + e.message);
  }
}

let _chgSwitchesDirty = false;

function chgMarkPending() {
  _chgSwitchesDirty = true;
  _svTuneUserEditing = true;
  syncFabState();
}

async function chgImmediateSwitchApply() {
  _svTuneUserEditing = true;
  if (chgIsBusy) {
    _chgSwitchesDirty = true;
    syncFabState();
    return;
  }
  chgSetBusy(true);
  try {
    await svoocTuneApplyCore(undefined, false);
    _chgSwitchesDirty = false;
  } catch (e) {
    _chgSwitchesDirty = true;
    toast('切换失败: ' + e.message);
  } finally {
    chgSetBusy(false);
    syncFabState();
    await chgRefreshStatus();
  }
}

async function sysRefreshCpulimit() {
  try {
    const out = await chgKsuExec(`sh "${CHG_CTL}" other_status`);
    const s = JSON.parse(out.trim());
    const disabled = Boolean(s.cpulimit_disabled);
    const sw = $('sysCpulimitSwitch');
    const badge = $('sysCpulimitBadge');
    const sub = $('sysCpulimitSub');
    if (sw) sw.checked = disabled;
    if (badge) {
      badge.textContent = disabled ? '已禁用' : '未禁用';
      badge.style.backgroundColor = disabled ? 'var(--chg-warn-bg)' : 'var(--md-surface-container-highest)';
      badge.style.color = disabled ? 'var(--chg-warn)' : 'var(--md-on-surface-variant)';
    }
    if (sub) {
      const pText = s.cpulimit_prop ? s.cpulimit_prop : '未设置';
      const nText = s.cpulimit_node_supported ? `disable_cpufreq_limit=${s.cpulimit_node_val}` : '无内核节点';
      sub.textContent = `${nText} · prop=${pText}`;
    }
  } catch (e) {
    if ($('sysCpulimitBadge')) $('sysCpulimitBadge').textContent = '读取失败';
  }
}

async function sysToggleCpulimit(disable) {
  try {
    const cmd = disable ? 'other_cpulimit_off' : 'other_cpulimit_on';
    const out = await chgKsuExec(`sh "${CHG_CTL}" ${cmd}`);
    if (out && out.includes('ERR:')) {
      toast(out.trim());
    } else {
      toast(disable ? '已禁用 cpulimit（注意游戏功耗可能异常升高）' : '已恢复原厂 cpulimit 限频保护');
    }
    await sysRefreshCpulimit();
  } catch (e) {
    toast('操作失败: ' + e.message);
    await sysRefreshCpulimit();
  }
}

async function chgSaveAndReload() {
  if (chgIsBusy || !beginBgTask('paneCharging', '部署充电控制中...')) return;
  for (const sec of chgParsedSections) {
    for (let i = 1; i < sec.rows.length; i++) {
      if (sec.rows[i].temp < sec.rows[i - 1].temp) {
        sec.rows.sort((a, b) => a.temp - b.temp);
        break;
      }
    }
  }
  chgSetBusy(true);
  try {
    const hasValidCurve = Array.isArray(chgParsedSections) &&
      chgParsedSections.some(s => s && Array.isArray(s.rows) && s.rows.length > 0);
    if (hasValidCurve) {
      const text = chgSerializeVisualToText();
      if (!text || !text.trim()) {
        throw new Error('曲线序列化结果为空，已中止写入');
      }
      const b64 = chgToBase64(text);
      await chgKsuExec(`sh "${CHG_CTL}" save "${chgCurrentFile}" "${b64}"`);
    }

    const mtkSw = $('mtkChgDisableSwitch');
    if (mtkSw && !mtkSw.disabled && chgLastStatus && chgLastStatus.mtk_supported) {
      const wantMtkDis = !!mtkSw.checked;
      if (wantMtkDis !== !!chgLastStatus.mtk_chg_disabled) {
        await chgKsuExec(`sh "${CHG_CTL}" ${wantMtkDis ? 'mtk_disable' : 'mtk_enable'}`);
      }
    }

    let svApplied = true;
    const svCard = $('svoocTuneCard');
    if (svCard && svCard.style.display !== 'none') {
      let svErr = '';
      try {
        await svoocTuneApplyCore(undefined, true);
      } catch (e) {
        svApplied = false;
        svErr = e && e.message ? e.message : '参数校验或驱动加载失败';
        logOut('控温参数未应用: ' + svErr);
      }
      toast(svApplied ? '已部署充电曲线与内核控温参数' : `曲线已保存；内核控温未应用: ${svErr}`);
    } else {
      toast('已保存普通充电曲线');
    }

    chgIsDirty = false;
    _chgSwitchesDirty = false;
    if (svApplied) _svTuneUserEditing = false;
    await chgLoadFile(chgCurrentFile, 'current');
    await chgRefreshStatus();
  } catch (e) {
    toast('部署失败: ' + e.message);
  } finally {
    chgSetBusy(false);
    endBgTask('paneCharging');
  }
}

async function chgRestoreFile() {
  if (chgIsBusy) return;
  if (!(await uiConfirm(`确定将 ${chgCurrentFile} 恢复为官方默认配置并重启充电服务吗？`, '恢复默认配置'))) return;
  chgSetBusy(true);
  try {
    await chgKsuExec(`sh "${CHG_CTL}" restore "${chgCurrentFile}"`);
    await chgKsuExec(`sh "${CHG_CTL}" reload`);
    toast('已恢复官方配置并重载');
    await chgLoadFile(chgCurrentFile, 'current');
    await chgRefreshStatus();
  } catch (e) {
    toast('恢复失败: ' + e.message);
  } finally {
    chgSetBusy(false);
  }
}

function chgEnsureInit() {
  if (chgInited) return;
  chgInited = true;
  const chk = $('chgChkDualCell');
  if (chk) chk.checked = chgIsDualCell;
  chgInitChartDrag();
  chgLoadFile(chgCurrentFile);
  chgRefreshStatus();
}

function chgStartPolling() {
  if (chgPollTimer) return;
  chgRefreshStatus();
  chgPollTimer = setInterval(chgRefreshStatus, 3000);
}

function openChgTipModal() {
  const m = $('chgTipModal');
  if (m) m.classList.add('open');
}

function closeChgTipModal() {
  const m = $('chgTipModal');
  if (m) m.classList.remove('open');
  try { localStorage.setItem('horae_chg_tip_seen_v1', '1'); } catch (e) {}
}

function chgMaybeShowFirstTip() {
  try {
    if (localStorage.getItem('horae_chg_tip_seen_v1') !== '1') {
      openChgTipModal();
    }
  } catch (e) {
    openChgTipModal();
  }
}

function chgStopPolling() {
  if (chgPollTimer) {
    clearInterval(chgPollTimer);
    chgPollTimer = null;
  }
}

/* ==================== Custom Liquid Glass Wallpaper Engine ==================== */
const LG_WALL_KEY = 'horae_lg_wall_v1';
const LG_WALL_BLUR_KEY = 'horae_lg_wall_blur_v1';
const LG_WALL_DIM_KEY = 'horae_lg_wall_dim_v1';

function lgUpdateWallScrim() {
  const scrim = $('lgWallpaperScrim');
  if (!scrim) return;
  const hasWall = document.body.classList.contains('has-wallpaper');
  if (!hasWall) {
    scrim.style.backgroundColor = 'transparent';
    return;
  }
  const dim = Math.max(0, Math.min(60, parseInt(localStorage.getItem(LG_WALL_DIM_KEY) || '18', 10) || 18));
  const isDark = document.documentElement.getAttribute('data-theme') === 'dark';
  scrim.style.backgroundColor = isDark
    ? `rgba(8, 8, 12, ${(dim / 100).toFixed(2)})`
    : `rgba(245, 245, 247, ${(dim / 100).toFixed(2)})`;
}

const LG_WALL_MODE_KEY = 'horae_lg_wall_mode';
let _lgWallCurMode = 'none';

function lgWallLabel(mode, blur, dim) {
  if (mode === 'system') return `已同步桌面壁纸 · 模糊 ${blur}px · 遮罩 ${dim}%`;
  return `已启用自定义壁纸 · 模糊 ${blur}px · 遮罩 ${dim}%`;
}

function lgApplyWallpaper(dataUrl, mode) {
  const layer = $('lgWallpaperLayer');
  const statusEl = $('lgWallStatus');
  const clearBtn = $('btnLgWallClear');
  const tuning = $('lgWallTuning');
  if (!layer) return;

  const blur = Math.max(0, Math.min(24, parseInt(localStorage.getItem(LG_WALL_BLUR_KEY) || '4', 10) || 4));
  const dim = Math.max(0, Math.min(60, parseInt(localStorage.getItem(LG_WALL_DIM_KEY) || '18', 10) || 18));

  if (dataUrl) {
    _lgWallCurMode = mode || 'custom';
    layer.style.backgroundImage = `url("${dataUrl}")`;
    layer.style.filter = `blur(${blur}px) saturate(118%)`;
    document.body.classList.add('has-wallpaper');
    if (statusEl) statusEl.textContent = lgWallLabel(_lgWallCurMode, blur, dim);
    if (clearBtn) clearBtn.style.display = '';
    if (tuning) tuning.style.display = (getUiStylePref() === 'glass') ? '' : 'none';
  } else {
    _lgWallCurMode = 'none';
    layer.style.backgroundImage = '';
    layer.style.filter = '';
    document.body.classList.remove('has-wallpaper');
    if (statusEl) statusEl.textContent = '当前使用默认极光氛围光';
    if (clearBtn) clearBtn.style.display = 'none';
    if (tuning) tuning.style.display = 'none';
  }
  if ($('lgWallBlurSlider')) $('lgWallBlurSlider').value = String(blur);
  if ($('lgWallBlurVal')) $('lgWallBlurVal').textContent = `${blur}px`;
  if ($('lgWallDimSlider')) $('lgWallDimSlider').value = String(dim);
  if ($('lgWallDimVal')) $('lgWallDimVal').textContent = `${dim}%`;
  lgUpdateWallScrim();
}

function lgExtractDominantHue(canvas) {
  const sw = Math.min(48, canvas.width), sh = Math.min(48, canvas.height);
  const tmp = document.createElement('canvas');
  tmp.width = sw; tmp.height = sh;
  tmp.getContext('2d').drawImage(canvas, 0, 0, sw, sh);
  const d = tmp.getContext('2d').getImageData(0, 0, sw, sh).data;
  let sinSum = 0, cosSum = 0, wSum = 0;
  for (let i = 0; i < d.length; i += 4) {
    const r = d[i] / 255, g = d[i + 1] / 255, b = d[i + 2] / 255;
    const max = Math.max(r, g, b), min = Math.min(r, g, b);
    const delta = max - min;
    if (delta < 0.08) continue;
    const l = (max + min) / 2;
    const s = delta / (1 - Math.abs(2 * l - 1));
    let h = 0;
    if (max === r) h = ((g - b) / delta) % 6;
    else if (max === g) h = (b - r) / delta + 2;
    else h = (r - g) / delta + 4;
    h = (h * 60 + 360) % 360;
    const rad = h * Math.PI / 180;
    const wt = s * s * (1 - Math.abs(l - 0.5));
    sinSum += Math.sin(rad) * wt;
    cosSum += Math.cos(rad) * wt;
    wSum += wt;
  }
  if (wSum <= 0) return null;
  return Math.round((Math.atan2(sinSum, cosSum) * 180 / Math.PI + 360) % 360);
}

function lgExtractHueFromUrl(url) {
  const img = new Image();
  img.onload = () => {
    try {
      const c = document.createElement('canvas');
      c.width = 48; c.height = 48;
      c.getContext('2d').drawImage(img, 0, 0, 48, 48);
      const hue = lgExtractDominantHue(c);
      if (hue !== null && typeof setMonetHue === 'function') {
        setMonetHue(hue, '桌面壁纸主色', false);
      }
    } catch (_) {}
  };
  img.src = url;
}

function lgDownscaleAndCacheSysWall(url, stamp) {
  return new Promise(resolve => {
    const img = new Image();
    img.onload = () => {
      try {
        const maxEdge = 720;
        const scale = Math.min(1, maxEdge / Math.max(img.width, img.height, 1));
        const cw = Math.max(1, Math.round(img.width * scale));
        const ch = Math.max(1, Math.round(img.height * scale));
        const c = document.createElement('canvas');
        c.width = cw; c.height = ch;
        c.getContext('2d').drawImage(img, 0, 0, cw, ch);
        const small = c.toDataURL('image/jpeg', 0.78);
        try {
          localStorage.setItem('horae_sys_wall_stamp', stamp);
          localStorage.setItem('horae_sys_wall_cache', small);
        } catch (_) {}
        resolve(small);
      } catch (_) {
        resolve(url);
      }
    };
    img.onerror = () => resolve(url);
    img.src = url;
  });
}

async function lgSyncSystemWallpaper(silent) {
  try {
    const out = (await chgKsuExec(`sh "${CHG_CTL}" sys_wallpaper`)).trim();
    if (out.startsWith('OK:')) {
      const stamp = out.slice(3).trim() || String(Date.now());
      const rawUrl = `./assets/sys_wallpaper.img?v=${encodeURIComponent(stamp)}`;
      let useUrl = rawUrl;
      try {
        localStorage.removeItem(LG_WALL_KEY);
        localStorage.setItem(LG_WALL_MODE_KEY, 'system');
        if (localStorage.getItem('horae_sys_wall_stamp') === stamp) {
          const cached = localStorage.getItem('horae_sys_wall_cache');
          if (cached && cached.startsWith('data:image/')) useUrl = cached;
        }
      } catch (_) {}
      if (useUrl === rawUrl) {
        useUrl = await lgDownscaleAndCacheSysWall(rawUrl, stamp);
      }
      lgApplyWallpaper(useUrl, 'system');
      const hasSavedHue = (() => { try { return !!localStorage.getItem('horae_monet_hue'); } catch (_) { return false; } })();
      if (!silent || !hasSavedHue) lgExtractHueFromUrl(useUrl);
      if (!silent && typeof toast === 'function') toast('已同步系统桌面壁纸');
      return true;
    }
    if (!silent && typeof toast === 'function') {
      toast('未检测到系统静态桌面壁纸（动态壁纸不支持）', 3200);
    }
  } catch (e) {
    if (!silent && typeof toast === 'function') {
      toast('同步桌面壁纸失败: ' + (e && e.message ? e.message : e), 3200);
    }
  }
  return false;
}

function lgOnWallpaperFile(input) {
  const file = input && input.files && input.files[0];
  if (!file) return;
  const reader = new FileReader();
  reader.onload = () => {
    const img = new Image();
    img.onload = () => {
      const maxEdge = 1080;
      const scale = Math.min(1, maxEdge / Math.max(img.width, img.height, 1));
      const cw = Math.max(1, Math.round(img.width * scale));
      const ch = Math.max(1, Math.round(img.height * scale));
      const canvas = document.createElement('canvas');
      canvas.width = cw;
      canvas.height = ch;
      canvas.getContext('2d').drawImage(img, 0, 0, cw, ch);
      const dataUrl = canvas.toDataURL('image/jpeg', 0.84);
      try {
        localStorage.setItem(LG_WALL_KEY, dataUrl);
        localStorage.setItem(LG_WALL_MODE_KEY, 'custom');
      } catch (e) {
        const small = canvas.toDataURL('image/jpeg', 0.62);
        try {
          localStorage.setItem(LG_WALL_KEY, small);
          localStorage.setItem(LG_WALL_MODE_KEY, 'custom');
        } catch (_) {}
      }
      lgApplyWallpaper(localStorage.getItem(LG_WALL_KEY) || dataUrl, 'custom');
      const hue = lgExtractDominantHue(canvas);
      if (hue !== null && typeof setMonetHue === 'function') {
        setMonetHue(hue, '壁纸主色', false);
      }
      if (typeof toast === 'function') toast('已应用自定义液态玻璃壁纸并提取主色');
    };
    img.src = reader.result;
  };
  reader.readAsDataURL(file);
  input.value = '';
}

function lgClearWallpaper() {
  try {
    localStorage.removeItem(LG_WALL_KEY);
    localStorage.setItem(LG_WALL_MODE_KEY, 'none');
  } catch (e) {}
  lgApplyWallpaper('', 'none');
  if (typeof toast === 'function') toast('已切换为默认极光氛围背景');
}

function lgSetWallBlur(v) {
  const blur = Math.max(0, Math.min(24, parseInt(v, 10) || 0));
  try { localStorage.setItem(LG_WALL_BLUR_KEY, String(blur)); } catch (e) {}
  const layer = $('lgWallpaperLayer');
  if (layer) layer.style.filter = `blur(${blur}px) saturate(118%)`;
  if ($('lgWallBlurVal')) $('lgWallBlurVal').textContent = `${blur}px`;
  const dim = parseInt(localStorage.getItem(LG_WALL_DIM_KEY) || '18', 10) || 18;
  if ($('lgWallStatus') && document.body.classList.contains('has-wallpaper')) {
    $('lgWallStatus').textContent = lgWallLabel(_lgWallCurMode, blur, dim);
  }
}

function lgSetWallDim(v) {
  const dim = Math.max(0, Math.min(60, parseInt(v, 10) || 0));
  try { localStorage.setItem(LG_WALL_DIM_KEY, String(dim)); } catch (e) {}
  if ($('lgWallDimVal')) $('lgWallDimVal').textContent = `${dim}%`;
  lgUpdateWallScrim();
  const blur = parseInt(localStorage.getItem(LG_WALL_BLUR_KEY) || '4', 10) || 4;
  if ($('lgWallStatus') && document.body.classList.contains('has-wallpaper')) {
    $('lgWallStatus').textContent = lgWallLabel(_lgWallCurMode, blur, dim);
  }
}

function lgBootWallpaperOnce() {
  if (_lgWallpaperBooted) return;
  _lgWallpaperBooted = true;
  try {
    const mode = localStorage.getItem(LG_WALL_MODE_KEY);
    const saved = localStorage.getItem(LG_WALL_KEY);
    if (mode === 'none') {
      lgApplyWallpaper('', 'none');
    } else if (saved && mode !== 'system') {
      lgApplyWallpaper(saved, 'custom');
    } else {
      lgSyncSystemWallpaper(true);
    }
  } catch (e) {}
}

(function initWallpaper() {
  try {
    if (window.ksu && typeof window.ksu.enableInsets === 'function') {
      window.ksu.enableInsets(true);
    }
  } catch (e) {}
  if (getUiStylePref() === 'glass') {
    lgBootWallpaperOnce();
  }
  const themeObs = new MutationObserver(lgUpdateWallScrim);
  themeObs.observe(document.documentElement, { attributes: true, attributeFilter: ['data-theme'] });
})();

function openWelcomeModal() {
  const m = $('welcomeModal');
  if (m) m.classList.add('open');
}

function closeWelcomeModal() {
  const m = $('welcomeModal');
  if (m) m.classList.remove('open');
  try { localStorage.setItem('myhorae_welcome_v1', '1'); } catch (e) {}
}

(function maybeShowWelcomeModal() {
  try {
    if (localStorage.getItem('myhorae_welcome_v1') !== '1') {
      openWelcomeModal();
    }
  } catch (e) {
    openWelcomeModal();
  }
})();

/* ==================== 充电曲线记录与 FAS 决策回放 (高性能 Canvas 时序引擎) ==================== */
let chgRecRows = [];
let chgRecKeyIndices = [];
let chgRecSelectedIdx = -1;
let chgRecSessions = [];
let chgRecActiveSession = '';
let chgRecLastNewestSession = '';
let chgRecLoadSeq = 0;
const CHG_REC_METRICS_KEY = 'horae_chg_rec_metrics_v1';
const CHG_REC_VIEW_MODE_KEY = 'horae_chg_rec_view_mode_v1';
const chgRecMetrics = { pwr: true, curr: true, vbat: false, soc: false, btemp: true };
let chgRecViewMode = 'split';

/* 视口状态：viewStart / viewEnd 为数据索引区间 [0, n-1]，支持按钮缩放、双指缩放/平移与单指滑动十字准星 */
let chgRecViewStart = 0;
let chgRecViewEnd = 0;
let chgRecCanvasInited = false;
let chgRecPlotBox = { l: 40, r: 38, t: 16, b: 24, w: 300, h: 220 };
let chgRecSplitPlotBox = { l: 4, r: 4, t: 8, b: 18, w: 300, h: 120 };

/* 从 localStorage 恢复曲线显示项与视图模式 */
function chgRecLoadSavedMetrics() {
  try {
    const raw = localStorage.getItem(CHG_REC_METRICS_KEY);
    if (raw) {
      const obj = JSON.parse(raw);
      if (obj && typeof obj === 'object') {
        ['pwr', 'curr', 'vbat', 'soc', 'btemp'].forEach(k => {
          if (typeof obj[k] === 'boolean') chgRecMetrics[k] = obj[k];
        });
      }
    }
    const vm = localStorage.getItem(CHG_REC_VIEW_MODE_KEY);
    if (vm === 'split' || vm === 'combined') chgRecViewMode = vm;
  } catch (_) {}
  chgRecSyncMetricButtons();
  chgRecApplyViewModeDom();
}

function chgRecApplyViewModeDom() {
  const splitWrap = $('chgRecSplitWrap');
  const combWrap = $('chgRecCombinedWrap');
  const btnS = $('chgRecModeSplit');
  const btnC = $('chgRecModeCombined');
  const isSplit = chgRecViewMode === 'split';
  if (splitWrap) splitWrap.style.display = isSplit ? '' : 'none';
  if (combWrap) combWrap.style.display = isSplit ? 'none' : '';
  if (btnS) btnS.classList.toggle('active', isSplit);
  if (btnC) btnC.classList.toggle('active', !isSplit);
}

function chgRecSetViewMode(mode) {
  chgRecViewMode = (mode === 'combined') ? 'combined' : 'split';
  try { localStorage.setItem(CHG_REC_VIEW_MODE_KEY, chgRecViewMode); } catch (_) {}
  chgRecApplyViewModeDom();
  chgRecRenderSvg();
}

function chgRecSaveMetrics() {
  try {
    localStorage.setItem(CHG_REC_METRICS_KEY, JSON.stringify(chgRecMetrics));
  } catch (_) {}
}

function chgRecSyncMetricButtons() {
  const wrap = $('chgRecMetricToggles');
  if (!wrap) return;
  wrap.querySelectorAll('button[data-m]').forEach(btn => {
    const k = btn.getAttribute('data-m');
    if (k && k in chgRecMetrics) {
      btn.classList.toggle('tonal-primary', !!chgRecMetrics[k]);
    }
  });
}

function chgRecFmtElapsed(sec) {
  const s = Math.max(0, Math.round(Number(sec) || 0));
  if (s === 0) return '0';
  if (s < 60) return `${s}s`;
  const m = Math.floor(s / 60);
  const r = s % 60;
  if (m < 60) return r === 0 ? `${m}m` : `${m}m${r}s`;
  const h = Math.floor(m / 60);
  const rm = m % 60;
  return rm === 0 ? `${h}h` : `${h}h${rm}m`;
}

function chgRecFmtDurZh(sec) {
  const s = Math.max(0, Math.round(Number(sec) || 0));
  if (s < 60) return `${s}秒`;
  const m = Math.floor(s / 60);
  const r = s % 60;
  if (m < 60) return r > 0 ? `${m}分${r}秒` : `${m}分钟`;
  const h = Math.floor(m / 60);
  const rm = m % 60;
  return `${h}小时${rm}分`;
}

function chgRecUpdateMetaBar() {
  const metaEl = $('chgRecCurrentMeta');
  const protoEl = $('chgRecProtoChip');
  if (!metaEl) return;
  const cur = chgRecSessions.find(x => x.fn === chgRecActiveSession) || chgRecSessions[0];
  if (!cur) {
    metaEl.textContent = '暂无充电记录';
    if (protoEl) protoEl.style.display = 'none';
    return;
  }
  metaEl.textContent = `${chgRecFmtDateTime(cur.t0)} ~ ${chgRecFmtTime(cur.t1)} · ${cur.cnt || 0} 点`;
  if (protoEl) {
    protoEl.textContent = cur.proto || 'DCP';
    protoEl.style.display = '';
  }
}

const FAS_LIMIT_LABELS = {
  0: ['全速拉升 / 冷区无限制', 'ok'],
  1: ['壳温回路主导限流', 'warn'],
  2: ['电芯温度回路主导限流', 'warn'],
  3: ['主板温升软护栏锁升', 'warn'],
  4: ['外部热源 / 散热恶化锁升', 'warn'],
  5: ['高压恒压段 / 四级软刹', 'warn'],
  6: ['触及硬红线或异常，退回原厂', 'err'],
};
const FAS_EXT_LABELS = { 0: '无外热', 1: 'SoC 高负载外热', 2: '环境/厚壳散热恶化' };

function chgRecFmtTime(ts) {
  const n = Number(ts);
  if (!Number.isFinite(n) || n <= 0) return '--:--:--';
  const d = new Date(n * 1000);
  const pad = x => String(x).padStart(2, '0');
  return `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
}

function chgRecFmtShortTime(ts) {
  const n = Number(ts);
  if (!Number.isFinite(n) || n <= 0) return '--:--';
  const d = new Date(n * 1000);
  const pad = x => String(x).padStart(2, '0');
  return `${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

function chgRecFmtDateTime(ts) {
  const n = Number(ts);
  if (!Number.isFinite(n) || n <= 0) return '--';
  const d = new Date(n * 1000);
  const pad = x => String(x).padStart(2, '0');
  return `${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

async function chgRecToggle(on) {
  const sw = $('chgRecSwitch');
  try {
    const r = await chgKsuExec(`sh "${CHG_CTL}" rec_toggle ${on ? 1 : 0}`);
    if (!r || r.includes('ERR:')) throw new Error((r || '无响应').trim());
    toast(on ? '已开启充电记录守护进程' : '已关闭充电记录守护进程');
    await chgRecRefreshStatusOnly(r);
  } catch (e) {
    if (sw) sw.checked = !on;
    toast('守护进程切换失败: ' + (e && e.message ? e.message : '未知错误'));
    await chgRecRefreshStatusOnly();
  }
}

async function chgRecRefreshStatusOnly(raw) {
  const txt = raw || await chgKsuExec(`sh "${CHG_CTL}" rec_status`).catch(() => '');
  const en = /\benabled=1\b/.test(txt);
  const run = /\brunning=1\b/.test(txt);
  const sw = $('chgRecSwitch');
  if (sw) sw.checked = en;
  const b = $('chgRecStateBadge');
  if (b) {
    b.textContent = '';
    if (!en) {
      b.className = 'status-dot err';
      b.title = '充电记录已关闭';
    } else if (run) {
      b.className = 'status-dot ok';
      b.title = '守护进程运行中';
    } else {
      b.className = 'status-dot warn';
      b.title = '守护进程待机';
    }
    b.setAttribute('aria-label', b.title);
  }
}

function chgRecOpenModal() {
  chgRecRenderModalList();
  const m = $('chgRecModal');
  if (m) m.classList.add('open');
}

function chgRecCloseModal() {
  const m = $('chgRecModal');
  if (m) m.classList.remove('open');
}

function chgRecRenderModalList() {
  const title = $('chgRecModalTitle');
  if (title) title.textContent = `充电记录 (${chgRecSessions.length})`;
  const list = $('chgRecModalList');
  if (!list) return;
  if (!chgRecSessions.length) {
    list.innerHTML = '<div style="text-align:center;padding:36px 12px;color:var(--md-on-surface-variant);font-size:13px">暂无充电记录；连接充电器后会自动记录</div>';
    return;
  }
  const escH = s => String(s || '').replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/'/g, '&#39;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  list.innerHTML = chgRecSessions.map(it => {
    const active = it.fn === chgRecActiveSession ? ' active' : '';
    const fnAttr = escH(it.fn);
    return `
      <div class="rec-session-item${active}" data-rec-act="select" data-rec-fn="${fnAttr}">
        <div style="min-width:0;flex:1">
          <div style="font-size:13.5px;font-weight:700;color:var(--md-on-surface)">${escH(chgRecFmtDateTime(it.t0))} ~ ${escH(chgRecFmtTime(it.t1))}</div>
          <div style="font-size:11.5px;color:var(--md-on-surface-variant);margin-top:2px">
            电量 ${escH(it.s0)}% → ${escH(it.s1)}% · 峰值 ${escH(it.maxp)}W · ${escH(it.proto || 'DCP')} · ${escH(it.cnt)} 点
          </div>
        </div>
        <button type="button" class="sm error-tonal" style="flex-shrink:0" data-rec-act="del" data-rec-fn="${fnAttr}">删除</button>
      </div>
    `;
  }).join('');
  list.querySelectorAll('[data-rec-act="select"]').forEach(row => {
    row.onclick = () => chgRecSelectSession(row.getAttribute('data-rec-fn') || '');
  });
  list.querySelectorAll('[data-rec-act="del"]').forEach(btn => {
    btn.onclick = (e) => {
      e.stopPropagation();
      chgRecDeleteSession(btn.getAttribute('data-rec-fn') || '');
    };
  });
}

async function chgRecSelectSession(fn) {
  chgRecActiveSession = fn;
  chgRecUpdateMetaBar();
  chgRecRenderModalList();
  chgRecCloseModal();
  await chgRecLoadSession(fn);
}

/* 汇总统计：平均功率、峰值功率、峰值电流、最高温度、+Wh 能量积分、限流瓶颈占比与分段效率 */
function chgRecUpdateSummary() {
  const elAvg  = $('chgRecStatAvgP');
  const elMax  = $('chgRecStatMaxP');
  const elMaxI = $('chgRecStatMaxI');
  const elT    = $('chgRecStatMaxT');
  const elDur  = $('chgRecStatDur');
  const elSoc  = $('chgRecSocChip');
  const elWh   = $('chgRecWhChip');
  const heroChips = $('chgRecHeroChips');
  const bnWrap = $('chgRecBottleneckWrap');
  const bnBar  = $('chgRecBottleneckBar');
  const bnLeg  = $('chgRecBottleneckLegend');
  const segCard = $('chgRecSegCard');
  const segList = $('chgRecSegList');

  if (!chgRecRows.length) {
    if (elAvg) elAvg.textContent = '--';
    if (elMax) elMax.textContent = '--';
    if (elMaxI) elMaxI.textContent = '--';
    if (elT) elT.textContent = '--';
    if (elDur) elDur.textContent = '--';
    if (heroChips) heroChips.style.display = 'none';
    if (bnWrap) bnWrap.style.display = 'none';
    if (segCard) segCard.style.display = 'none';
    return;
  }

  let sumP = 0, maxP = 0, maxI = 0, maxBT = 0, maxST = 0, wh = 0;
  let cFull = 0, cTherm = 0, cCv = 0, cRed = 0, cOff = 0;
  const segDefs = [
    { label: '0-20%',   lo: 0,  hi: 20,  sumP: 0, sumT: 0, cnt: 0, sec: 0 },
    { label: '20-40%',  lo: 20, hi: 40,  sumP: 0, sumT: 0, cnt: 0, sec: 0 },
    { label: '40-60%',  lo: 40, hi: 60,  sumP: 0, sumT: 0, cnt: 0, sec: 0 },
    { label: '60-80%',  lo: 60, hi: 80,  sumP: 0, sumT: 0, cnt: 0, sec: 0 },
    { label: '80-100%', lo: 80, hi: 101, sumP: 0, sumT: 0, cnt: 0, sec: 0 },
  ];

  for (let i = 0; i < chgRecRows.length; i++) {
    const r = chgRecRows[i];
    sumP += r.pwr;
    if (r.pwr > maxP) maxP = r.pwr;
    if (r.curr > maxI) maxI = r.curr;
    if (r.btemp > maxBT) maxBT = r.btemp;
    if (r.stemp > maxST) maxST = r.stemp;

    let dt = 0;
    if (i > 0) {
      dt = Math.max(0, Math.min(30, r.ts - chgRecRows[i - 1].ts));
      wh += ((r.pwr + chgRecRows[i - 1].pwr) * 0.5 * dt) / 3600;
    }

    if (r.fasEn !== 1) cOff++;
    else if (r.fasLim === 0) cFull++;
    else if (r.fasLim >= 1 && r.fasLim <= 4) cTherm++;
    else if (r.fasLim === 5) cCv++;
    else cRed++;

    const seg = segDefs.find(s => r.soc >= s.lo && r.soc < s.hi) || segDefs[segDefs.length - 1];
    seg.sumP += r.pwr;
    seg.sumT += r.btemp;
    seg.cnt++;
    seg.sec += (i > 0 ? dt : 0);
  }

  const n = chgRecRows.length;
  const avgP = sumP / n;
  const first = chgRecRows[0];
  const last = chgRecRows[n - 1];
  const durSec = Math.max(0, last.ts - first.ts);
  const dSoc = last.soc - first.soc;

  if (heroChips) heroChips.style.display = '';
  if (elDur) elDur.textContent = `耗时 ${chgRecFmtDurZh(durSec)}`;
  if (elSoc) elSoc.textContent = `${first.soc}% → ${last.soc}% (${dSoc >= 0 ? '+' : ''}${dSoc}%)`;
  if (elWh) elWh.textContent = `+${wh.toFixed(1)} Wh`;

  if (elAvg) elAvg.textContent = `${avgP.toFixed(1)}W`;
  if (elMax) elMax.textContent = `${maxP.toFixed(1)}W`;
  if (elMaxI) elMaxI.textContent = `${maxI.toFixed(2)}A`;
  if (elT) elT.textContent = `${Math.max(maxBT, maxST).toFixed(1)}°C`;

  /* 限流瓶颈占比进度条 */
  if (bnWrap && bnBar && bnLeg) {
    const items = [
      { name: '全速', cnt: cFull,  color: '#22c55e' },
      { name: '温控', cnt: cTherm, color: '#f59e0b' },
      { name: '高压CV', cnt: cCv,  color: '#8b5cf6' },
      { name: '红线', cnt: cRed,   color: '#ef4444' },
      { name: '未接管', cnt: cOff, color: '#94a3b8' },
    ].filter(x => x.cnt > 0);
    if (items.length) {
      bnWrap.style.display = '';
      bnBar.innerHTML = items.map(x =>
        `<div class="rec-bn-seg" style="width:${(x.cnt / n * 100).toFixed(1)}%;background:${x.color}"></div>`
      ).join('');
      bnLeg.innerHTML = items.map(x =>
        `<span class="rec-bn-item"><span class="rec-bn-dot" style="background:${x.color}"></span>${x.name} ${Math.round(x.cnt / n * 100)}%</span>`
      ).join('');
    } else {
      bnWrap.style.display = 'none';
    }
  }

  /* 分段充电效率卡片 */
  if (segCard && segList) {
    const activeSegs = segDefs.filter(s => s.cnt > 0);
    if (activeSegs.length >= 1) {
      const peakSegAvg = Math.max(10, ...activeSegs.map(s => s.sumP / s.cnt));
      segCard.style.display = '';
      segList.innerHTML = activeSegs.map(s => {
        const sAvgP = s.sumP / s.cnt;
        const sAvgT = s.sumT / s.cnt;
        const pct = Math.max(6, Math.min(100, (sAvgP / peakSegAvg) * 100));
        return `
          <div class="rec-seg-row">
            <span class="rec-seg-lbl">${s.label}</span>
            <div class="rec-seg-track"><div class="rec-seg-fill" style="width:${pct.toFixed(1)}%"></div></div>
            <span class="rec-seg-num">${sAvgP.toFixed(1)}W</span>
            <span class="rec-seg-sub">${sAvgT.toFixed(1)}°</span>
            <span class="rec-seg-sub">${chgRecFmtElapsed(s.sec)}</span>
          </div>
        `;
      }).join('');
    } else {
      segCard.style.display = 'none';
    }
  }
}

async function chgRecRefresh() {
  chgRecInitCanvasEvents();
  chgRecLoadSavedMetrics();
  const [, listRaw] = await Promise.all([
    chgRecRefreshStatusOnly(),
    chgKsuExec(`sh "${CHG_CTL}" rec_list`).catch(() => ''),
  ]);
  const lines = String(listRaw || '').trim().split('\n').filter(l => l.includes('|'));
  chgRecSessions = lines.map(l => {
    const [fn, t0, t1, cnt, maxp, s0, s1, proto] = l.split('|');
    return { fn, t0, t1, cnt, maxp, s0, s1, proto };
  });
  if (!chgRecSessions.length) {
    chgRecActiveSession = '';
    chgRecLastNewestSession = '';
    chgRecRows = [];
    chgRecKeyIndices = [];
    chgRecSelectedIdx = -1;
    chgRecViewStart = 0;
    chgRecViewEnd = 0;
    chgRecUpdateMetaBar();
    chgRecUpdateSummary();
    chgRecRenderSvg();
    chgRecRenderNodeDetail(-1);
    chgRecRenderModalList();
    return;
  }
  /*
   * 新充电会话自动跟进：
   * 只要检测到产生了比上次已知更新的记录文件（newest !== chgRecLastNewestSession），
   * 自动切换至最新会话，避免仍停留在上一次充电记录中需手动切换。
   */
  const newest = chgRecSessions[0].fn;
  const hasNewSession = !!(chgRecLastNewestSession && newest !== chgRecLastNewestSession);
  if (!chgRecActiveSession || hasNewSession || !chgRecSessions.some(x => x.fn === chgRecActiveSession)) {
    chgRecActiveSession = newest;
    if (hasNewSession) toast('检测到新充电记录，已自动切换');
  }
  chgRecLastNewestSession = newest;
  chgRecUpdateMetaBar();
  chgRecRenderModalList();
  await chgRecLoadSession(chgRecActiveSession);
}

async function chgRecLoadSession(name, preserveView = false, incremental = false) {
  if (!name) return;
  const seq = ++chgRecLoadSeq;
  const prevLen = chgRecRows.length;
  const canInc = !!(incremental && preserveView && prevLen > 0);
  const cmd = canInc
    ? `sh "${CHG_CTL}" rec_read ${q(name)} ${prevLen + 1}`
    : `sh "${CHG_CTL}" rec_read ${q(name)}`;
  const raw = await chgKsuExec(cmd).catch(() => '');
  if (seq !== chgRecLoadSeq) return;
  const prevLast = Math.max(0, prevLen - 1);
  const wasZoomed = preserveView && prevLen > 1 && (chgRecViewStart > 0 || chgRecViewEnd < prevLast);
  const wasFollowingTail = !preserveView || prevLen === 0 || chgRecSelectedIdx >= prevLast;
  const prevStart = chgRecViewStart;
  const prevEnd = chgRecViewEnd;
  const prevSel = chgRecSelectedIdx;
  const lines = String(raw || '').trim().split('\n').filter(Boolean);
  const newRows = [];
  for (let i = 0; i < lines.length; i++) {
    if (!canInc && i === 0 && lines[i].startsWith('ts\t')) continue;
    if (lines[i].startsWith('ts\t')) continue;
    const c = lines[i].split('\t');
    if (c.length < 13) continue;
    newRows.push({
      ts: Number(c[0]) || 0,
      soc: Number(c[1]) || 0,
      vbat: (Number(c[2]) || 0) / 1000,
      curr: Math.abs(Number(c[3]) || 0) / 1000,
      pwr: Math.abs(Number(c[4]) || 0),
      btemp: (Number(c[5]) || 0) / 10,
      stemp: (Number(c[6]) || 0) / 10,
      fasOut: Number(c[7]) || 0,
      fasLim: Number(c[8]) || 0,
      fasExt: Number(c[9]) || 0,
      fasEn: Number(c[10]) || 0,
      fasTgt: (Number(c[11]) || 0) / 10,
      proto: c[12] || 'DCP',
      reasons: [],
    });
  }
  if (canInc && !newRows.length) return;
  const rows = canInc ? chgRecRows.concat(newRows) : newRows;
  chgRecRows = rows;
  const keys = [];
  for (let i = 0; i < rows.length; i++) {
    const r = rows[i];
    const reasons = [];
    if (i === 0) reasons.push('充电开始');
    else if (i === rows.length - 1) reasons.push('最近采样');
    else {
      const p = rows[i - 1];
      if (r.fasLim !== p.fasLim) reasons.push('FAS 策略切换');
      if (r.fasExt !== p.fasExt) reasons.push('外热状态变化');
      if (r.fasEn !== p.fasEn) reasons.push(r.fasEn ? 'FAS 接管开启' : 'FAS 退回原厂');
      if (r.proto !== p.proto) reasons.push(`协议切换(${r.proto})`);
      if (Math.abs(r.pwr - p.pwr) >= 8) reasons.push('功率阶跃');
    }
    r.reasons = reasons;
    if (reasons.length) keys.push(i);
  }
  chgRecKeyIndices = keys;
  const newLast = Math.max(0, rows.length - 1);
  if (preserveView && rows.length > 0) {
    if (wasZoomed) {
      chgRecViewStart = Math.max(0, Math.min(prevStart, newLast));
      chgRecViewEnd = Math.max(chgRecViewStart, Math.min(prevEnd, newLast));
    } else {
      chgRecViewStart = 0;
      chgRecViewEnd = newLast;
    }
    chgRecSelectedIdx = wasFollowingTail ? newLast : Math.max(0, Math.min(prevSel, newLast));
  } else {
    chgRecViewStart = 0;
    chgRecViewEnd = newLast;
    chgRecSelectedIdx = rows.length ? newLast : -1;
  }
  chgRecUpdateZoomLbl();
  chgRecUpdateSummary();
  chgRecRenderSvg();
  chgRecRenderNodeDetail(chgRecSelectedIdx);
}

async function chgRecDeleteSession(name) {
  if (!name) return;
  if (!(await uiConfirm(`确认删除这条充电记录？\n${name}`, '删除充电记录'))) return;
  await chgKsuExec(`sh "${CHG_CTL}" rec_del ${q(name)}`).catch(() => '');
  toast('已删除该条充电记录');
  if (chgRecActiveSession === name) chgRecActiveSession = '';
  await chgRecRefresh();
}

async function chgRecClear() {
  if (!(await uiConfirm('确认清空全部充电记录日志？', '清空充电记录'))) return;
  await chgKsuExec(`sh "${CHG_CTL}" rec_clear`).catch(() => '');
  toast('已清空充电记录');
  await chgRecRefresh();
}

function chgRecToggleMetric(m, btn) {
  chgRecMetrics[m] = !chgRecMetrics[m];
  if (btn) btn.classList.toggle('tonal-primary', chgRecMetrics[m]);
  chgRecSaveMetrics();
  chgRecRenderSvg();
}

function chgRecUpdateZoomLbl() {
  const lbl = $('chgRecZoomLbl');
  if (!lbl) return;
  const total = Math.max(1, chgRecRows.length - 1);
  const span = Math.max(1, chgRecViewEnd - chgRecViewStart);
  const z = total / span;
  lbl.textContent = `${z.toFixed(1)}x`;
}

function chgRecResetZoom() {
  chgRecViewStart = 0;
  chgRecViewEnd = Math.max(0, chgRecRows.length - 1);
  chgRecUpdateZoomLbl();
  chgRecRenderSvg();
}

function chgRecZoom(factor, anchorIdx) {
  const n = chgRecRows.length;
  if (n <= 4) return;
  const curSpan = Math.max(4, chgRecViewEnd - chgRecViewStart);
  const newSpan = Math.max(4, Math.min(n - 1, Math.round(curSpan / factor)));
  const center = (typeof anchorIdx === 'number' && anchorIdx >= 0)
    ? anchorIdx
    : (chgRecSelectedIdx >= chgRecViewStart && chgRecSelectedIdx <= chgRecViewEnd
      ? chgRecSelectedIdx
      : Math.round((chgRecViewStart + chgRecViewEnd) / 2));
  const ratio = (center - chgRecViewStart) / Math.max(1, curSpan);
  let ns = Math.round(center - ratio * newSpan);
  let ne = ns + newSpan;
  if (ns < 0) { ns = 0; ne = newSpan; }
  if (ne > n - 1) { ne = n - 1; ns = Math.max(0, ne - newSpan); }
  chgRecViewStart = ns;
  chgRecViewEnd = ne;
  chgRecUpdateZoomLbl();
  chgRecRenderSvg();
}

function chgRecStepEvent(dir) {
  if (!chgRecKeyIndices.length) return;
  let target = chgRecKeyIndices[0];
  if (dir > 0) {
    target = chgRecKeyIndices.find(i => i > chgRecSelectedIdx);
    if (target === undefined) target = chgRecKeyIndices[chgRecKeyIndices.length - 1];
  } else {
    for (let k = chgRecKeyIndices.length - 1; k >= 0; k--) {
      if (chgRecKeyIndices[k] < chgRecSelectedIdx) { target = chgRecKeyIndices[k]; break; }
    }
  }
  chgRecSelectNode(target);
  /* 若目标事件在当前缩放视口外，自动平移视口居中显示 */
  if (target < chgRecViewStart || target > chgRecViewEnd) {
    const span = Math.max(4, chgRecViewEnd - chgRecViewStart);
    let ns = Math.max(0, target - Math.floor(span / 2));
    let ne = Math.min(chgRecRows.length - 1, ns + span);
    ns = Math.max(0, ne - span);
    chgRecViewStart = ns;
    chgRecViewEnd = ne;
    chgRecRenderSvg();
  }
}

function chgRecSelectNode(idx) {
  if (idx < 0 || idx >= chgRecRows.length) return;
  chgRecSelectedIdx = idx;
  chgRecRenderSvg();
  chgRecRenderNodeDetail(idx);
}

function chgRecRenderNodeDetail(idx) {
  const box = $('chgRecNodeDetail');
  const vp = $('chgRecValPwr');
  const vt = $('chgRecValTemp');
  const vc = $('chgRecValCurr');
  if (!box) return;
  if (idx < 0 || !chgRecRows[idx]) {
    box.innerHTML = '暂无采样数据';
    if (vp) vp.textContent = '--';
    if (vt) vt.textContent = '--';
    if (vc) vc.textContent = '--';
    return;
  }
  const r = chgRecRows[idx];
  const t0 = chgRecRows[0] ? chgRecRows[0].ts : r.ts;
  const elapsed = chgRecFmtElapsed(Math.max(0, r.ts - t0));
  if (vp) vp.innerHTML = `<span style="color:#ef4444">${r.pwr.toFixed(1)}W</span> · <span style="color:#22c55e">${r.soc}%</span>`;
  if (vt) vt.innerHTML = `<span style="color:#f97316">${r.btemp.toFixed(1)}°</span>` + (r.stemp > 0 ? ` · <span style="color:#06b6d4">${r.stemp.toFixed(1)}°</span>` : '');
  if (vc) vc.innerHTML = `<span style="color:#3b82f6">${r.curr.toFixed(2)}A</span> · <span style="color:#8b5cf6">${r.vbat.toFixed(3)}V</span>`;

  const [limText, limCls] = FAS_LIMIT_LABELS[r.fasLim] || [`策略码 ${r.fasLim}`, ''];
  const extText = FAS_EXT_LABELS[r.fasExt] || `外热(${r.fasExt})`;
  const reasonTag = r.reasons && r.reasons.length
    ? `<span class="badge-tonal" style="font-size:10px;padding:1px 6px;margin-left:5px">${r.reasons.join(' · ')}</span>`
    : '';
  const fasState = r.fasEn === 1
    ? `<span class="pill ${limCls || 'ok'}" style="font-size:10.5px;padding:1px 7px">FAS · ${limText}</span>`
    : `<span class="pill" style="font-size:10.5px;padding:1px 7px">未接管 / 原厂</span>`;

  box.innerHTML = `
    <div style="display:flex;align-items:center;justify-content:space-between;gap:6px;flex-wrap:wrap">
      <div style="font-weight:700;color:var(--md-on-surface);font-size:12px">
        ${chgRecFmtTime(r.ts)} <span style="font-weight:500;opacity:0.7">+${elapsed}</span> · ${r.proto}
        <span style="font-weight:400;opacity:0.6;font-size:11px">(#${idx + 1}/${chgRecRows.length})</span>${reasonTag}
      </div>
      ${fasState}
    </div>
    <div class="rec-detail-grid">
      <div class="rec-detail-cell"><div class="rec-detail-k">功率</div><div class="rec-detail-v" style="color:#ef4444">${r.pwr.toFixed(1)}W</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">电流</div><div class="rec-detail-v" style="color:#3b82f6">${r.curr.toFixed(2)}A</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">电压</div><div class="rec-detail-v" style="color:#8b5cf6">${r.vbat.toFixed(3)}V</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">电量</div><div class="rec-detail-v" style="color:#22c55e">${r.soc}%</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">电芯</div><div class="rec-detail-v" style="color:#f97316">${r.btemp.toFixed(1)}°C</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">壳温</div><div class="rec-detail-v" style="color:#06b6d4">${r.stemp > 0 ? r.stemp.toFixed(1) + '°C' : '--'}</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">目标流</div><div class="rec-detail-v">${r.fasOut > 0 ? (r.fasOut / 1000).toFixed(2) + 'A' : '--'}</div></div>
      <div class="rec-detail-cell"><div class="rec-detail-k">目标温</div><div class="rec-detail-v">${r.fasTgt > 0 ? r.fasTgt.toFixed(1) + '°C' : '--'}</div></div>
    </div>
    <div style="margin-top:6px;font-size:11px;color:var(--md-on-surface-variant)">
      外热判定: <b style="color:var(--md-on-surface)">${extText}</b>
    </div>
  `;
}

/* 绑定 Canvas 手指滑动十字准星与双指捏合缩放（综合图 + 3张分图联动） */
function chgRecInitCanvasEvents() {
  if (chgRecCanvasInited) return;
  const cvsMain = $('chgRecCanvas');
  if (!cvsMain) return;
  chgRecCanvasInited = true;

  const bindCanvas = (cvs, getBox) => {
    if (!cvs) return;
    const ptrs = new Map();
    let pinchDist0 = 0;
    let pinchMidX0 = 0;

    const clientXToIdx = (clientX) => {
      const rect = cvs.getBoundingClientRect();
      const x = clientX - rect.left;
      const box = getBox();
      const frac = Math.max(0, Math.min(1, (x - box.l) / Math.max(1, box.w)));
      const span = Math.max(0, chgRecViewEnd - chgRecViewStart);
      return Math.max(0, Math.min(chgRecRows.length - 1, Math.round(chgRecViewStart + frac * span)));
    };

    cvs.addEventListener('pointerdown', (e) => {
      if (!chgRecRows.length) return;
      ptrs.set(e.pointerId, { x: e.clientX, y: e.clientY });
      try { cvs.setPointerCapture(e.pointerId); } catch (_) {}
      if (ptrs.size === 2) {
        const a = Array.from(ptrs.values());
        pinchDist0 = Math.hypot(a[0].x - a[1].x, a[0].y - a[1].y);
        pinchMidX0 = (a[0].x + a[1].x) / 2;
      } else if (ptrs.size === 1) {
        chgRecSelectNode(clientXToIdx(e.clientX));
      }
    });

    cvs.addEventListener('pointermove', (e) => {
      if (!ptrs.has(e.pointerId) || !chgRecRows.length) return;
      ptrs.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (ptrs.size === 2 && pinchDist0 > 12) {
        const a = Array.from(ptrs.values());
        const dist = Math.hypot(a[0].x - a[1].x, a[0].y - a[1].y);
        const midX = (a[0].x + a[1].x) / 2;
        const ratio = dist / pinchDist0;
        if (ratio > 1.12 || ratio < 0.89) {
          chgRecZoom(ratio, clientXToIdx(midX));
          pinchDist0 = dist;
          pinchMidX0 = midX;
        } else if (chgRecViewEnd - chgRecViewStart < chgRecRows.length - 1) {
          const dx = midX - pinchMidX0;
          const span = Math.max(1, chgRecViewEnd - chgRecViewStart);
          const shift = Math.round((-dx / Math.max(1, getBox().w)) * span);
          if (shift !== 0) {
            let ns = Math.max(0, Math.min(chgRecRows.length - 1 - span, chgRecViewStart + shift));
            chgRecViewStart = ns;
            chgRecViewEnd = Math.min(chgRecRows.length - 1, ns + span);
            pinchMidX0 = midX;
            chgRecRenderSvg();
          }
        }
      } else if (ptrs.size === 1) {
        const idx = clientXToIdx(e.clientX);
        if (idx !== chgRecSelectedIdx) chgRecSelectNode(idx);
      }
    });

    const endPtr = (e) => {
      ptrs.delete(e.pointerId);
      if (ptrs.size < 2) { pinchDist0 = 0; pinchMidX0 = 0; }
    };
    cvs.addEventListener('pointerup', endPtr);
    cvs.addEventListener('pointercancel', endPtr);
  };

  bindCanvas(cvsMain, () => chgRecPlotBox);
  bindCanvas($('chgRecCanvasPwr'), () => chgRecSplitPlotBox);
  bindCanvas($('chgRecCanvasTemp'), () => chgRecSplitPlotBox);
  bindCanvas($('chgRecCanvasCurr'), () => chgRecSplitPlotBox);

  window.addEventListener('resize', () => {
    if (getActivePaneId() === 'paneRecords') chgRecRenderSvg();
  });
  if (typeof ResizeObserver === 'function') {
    const ro = new ResizeObserver(() => {
      if (getActivePaneId() === 'paneRecords') chgRecRenderSvg();
    });
    ['chgRecChartWrap', 'chgRecBoxPwr'].forEach(id => {
      const el = $(id);
      if (el) ro.observe(el);
    });
  }
}

/* Scene 风格细方格分图渲染器：支持 FAS 瓶颈色带、双曲线、淡参考线、经过时间 X 轴与联动十字准星 */
function chgRecDrawSubChart(cvsId, boxId, cfg) {
  const cvs = $(cvsId);
  const wrap = $(boxId);
  if (!cvs || !wrap) return false;
  const rectW = Math.round(wrap.getBoundingClientRect().width);
  const rectH = Math.round(wrap.getBoundingClientRect().height);
  if (rectW <= 0) return false;

  const cssW = Math.max(200, rectW);
  const cssH = Math.max(100, rectH || 126);
  const dpr = Math.min(3, window.devicePixelRatio || 1);
  if (cvs.width !== Math.round(cssW * dpr) || cvs.height !== Math.round(cssH * dpr)) {
    cvs.width = Math.round(cssW * dpr);
    cvs.height = Math.round(cssH * dpr);
  }
  const ctx = cvs.getContext('2d');
  if (!ctx) return true;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, cssW, cssH);

  const cs = getComputedStyle(document.documentElement);
  const colText = (cs.getPropertyValue('--md-on-surface-variant') || '#888').trim();
  const colGrid = (cs.getPropertyValue('--md-outline-variant') || 'rgba(128,128,128,0.20)').trim();
  const colPri  = (cs.getPropertyValue('--md-primary') || '#3b82f6').trim();

  if (!chgRecRows.length) {
    ctx.fillStyle = colText;
    ctx.font = '12px sans-serif';
    ctx.textAlign = 'center';
    ctx.fillText('暂无充电曲线数据', cssW / 2, cssH / 2);
    return true;
  }

  const sIdx = Math.max(0, Math.min(chgRecRows.length - 1, chgRecViewStart));
  const eIdx = Math.max(sIdx, Math.min(chgRecRows.length - 1, chgRecViewEnd));
  const visCount = eIdx - sIdx + 1;

  const pad = { l: 4, r: 4, t: 12, b: 18 };
  const pw = cssW - pad.l - pad.r;
  const ph = cssH - pad.t - pad.b;
  chgRecSplitPlotBox = { l: pad.l, r: pad.r, t: pad.t, b: pad.b, w: pw, h: ph };
  const xAt = (i) => pad.l + (visCount <= 1 ? pw / 2 : ((i - sIdx) / (visCount - 1)) * pw);

  /* 1. FAS 瓶颈淡色带（仅在主功率图上绘制，保持温度/电流图通透清爽） */
  if (cfg.showBands) {
    for (let i = sIdx; i <= eIdx; i++) {
      const lim = chgRecRows[i].fasLim;
      let bg = '';
      if (lim >= 1 && lim <= 4) bg = 'rgba(245,158,11,0.10)';
      else if (lim === 5) bg = 'rgba(139,92,246,0.10)';
      else if (lim === 6) bg = 'rgba(239,68,68,0.12)';
      if (!bg) continue;
      const x0 = i === sIdx ? pad.l : (xAt(i - 1) + xAt(i)) / 2;
      const x1 = i === eIdx ? pad.l + pw : (xAt(i) + xAt(i + 1)) / 2;
      ctx.fillStyle = bg;
      ctx.fillRect(x0, pad.t, Math.max(1, x1 - x0), ph);
    }
  }

  /* 2. Scene 风格细腻水平 + 垂直方格网格 */
  ctx.save();
  ctx.strokeStyle = colGrid;
  ctx.globalAlpha = 0.55;
  ctx.lineWidth = 0.75;
  const hSteps = 4;
  for (let g = 0; g <= hSteps; g++) {
    const gy = pad.t + ph * (1 - g / hSteps);
    ctx.beginPath();
    ctx.moveTo(pad.l, gy);
    ctx.lineTo(pad.l + pw, gy);
    ctx.stroke();
  }
  const vSteps = 5;
  for (let v = 0; v <= vSteps; v++) {
    const gx = pad.l + (pw * v) / vSteps;
    ctx.beginPath();
    ctx.moveTo(gx, pad.t);
    ctx.lineTo(gx, pad.t + ph);
    ctx.stroke();
  }
  ctx.restore();

  /* 3. 左右 Y 轴内嵌刻度（仅 3 档：底/中/顶，清爽不遮曲线） */
  ctx.font = '9.5px sans-serif';
  const leftAxis = cfg.series[0];
  const rightAxis = cfg.rightAxis || null;
  for (let g = 0; g <= 2; g++) {
    const frac = g / 2;
    const gy = pad.t + ph * (1 - frac);
    const lv = leftAxis.min + (leftAxis.max - leftAxis.min) * frac;
    ctx.fillStyle = leftAxis.color;
    ctx.textAlign = 'left';
    ctx.fillText(leftAxis.fmt(lv), pad.l + 2, g === 0 ? gy - 2 : gy + (g === 2 ? 9 : -2));
    if (rightAxis) {
      const rv = rightAxis.min + (rightAxis.max - rightAxis.min) * frac;
      ctx.fillStyle = rightAxis.color;
      ctx.textAlign = 'right';
      ctx.fillText(rightAxis.fmt(rv), pad.l + pw - 2, g === 0 ? gy - 2 : gy + (g === 2 ? 9 : -2));
    }
  }

  /* 4. 经过时间 X 轴刻度（Scene 风格：0, 10m, 20m, 30m） */
  ctx.fillStyle = colText;
  ctx.font = '9.5px sans-serif';
  const t0 = chgRecRows[0].ts;
  const xTicks = Math.min(5, visCount);
  for (let k = 0; k < xTicks; k++) {
    const ti = xTicks <= 1 ? sIdx : Math.round(sIdx + (k / (xTicks - 1)) * (eIdx - sIdx));
    const tx = xAt(ti);
    ctx.textAlign = k === 0 ? 'left' : (k === xTicks - 1 ? 'right' : 'center');
    ctx.fillText(chgRecFmtElapsed(chgRecRows[ti].ts - t0), tx, cssH - 4);
  }

  /* 5. 绘制各条折线 */
  cfg.series.forEach(s => {
    if (s.skip) return;
    const span = Math.max(s.max - s.min, 0.001);
    const yAt = (v) => pad.t + ph - Math.max(0, Math.min(1, (v - s.min) / span)) * ph;

    ctx.save();
    ctx.beginPath();
    let started = false;
    for (let i = sIdx; i <= eIdx; i++) {
      const val = s.get(chgRecRows[i]);
      if (s.ignoreZero && val <= 0) continue;
      const px = xAt(i);
      const py = yAt(val);
      if (!started) { ctx.moveTo(px, py); started = true; }
      else ctx.lineTo(px, py);
    }
    if (!started) { ctx.restore(); return; }
    ctx.strokeStyle = s.color;
    ctx.lineWidth = s.width || 1.8;
    if (s.dash) ctx.setLineDash(s.dash);
    if (s.alpha != null) ctx.globalAlpha = s.alpha;
    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';
    ctx.stroke();

    if (s.fill && visCount >= 2) {
      ctx.setLineDash([]);
      ctx.lineTo(xAt(eIdx), pad.t + ph);
      ctx.lineTo(xAt(sIdx), pad.t + ph);
      ctx.closePath();
      const grad = ctx.createLinearGradient(0, pad.t, 0, pad.t + ph);
      grad.addColorStop(0, s.fillTop);
      grad.addColorStop(1, s.fillBot);
      ctx.fillStyle = grad;
      ctx.fill();
    }
    ctx.restore();
  });

  /* 6. 联动十字准星与高亮点 */
  if (chgRecSelectedIdx >= sIdx && chgRecSelectedIdx <= eIdx) {
    const sx = xAt(chgRecSelectedIdx);
    ctx.save();
    ctx.strokeStyle = colPri;
    ctx.lineWidth = 1.1;
    ctx.setLineDash([3, 3]);
    ctx.beginPath();
    ctx.moveTo(sx, pad.t);
    ctx.lineTo(sx, pad.t + ph);
    ctx.stroke();
    ctx.setLineDash([]);

    const r = chgRecRows[chgRecSelectedIdx];
    cfg.series.forEach(s => {
      if (s.skip || s.noDot) return;
      const val = s.get(r);
      if (s.ignoreZero && val <= 0) return;
      const span = Math.max(s.max - s.min, 0.001);
      const sy = pad.t + ph - Math.max(0, Math.min(1, (val - s.min) / span)) * ph;
      ctx.beginPath();
      ctx.arc(sx, sy, 3.5, 0, Math.PI * 2);
      ctx.fillStyle = s.color;
      ctx.fill();
      ctx.lineWidth = 1.4;
      ctx.strokeStyle = '#ffffff';
      ctx.stroke();
    });
    ctx.restore();
  }
  return true;
}

function chgRecRenderSplitCharts() {
  const wrap = $('chgRecBoxPwr');
  if (wrap && wrap.getBoundingClientRect().width <= 0) {
    requestAnimationFrame(() => {
      if (wrap.getBoundingClientRect().width > 0) chgRecRenderSplitCharts();
    });
    return;
  }

  let maxPwr = 20, maxCurr = 2, maxTemp = 45, minTemp = 26, hasShell = false;
  let minV = 3.6, maxV = 4.55;
  if (chgRecRows.length) {
    const sIdx = Math.max(0, Math.min(chgRecRows.length - 1, chgRecViewStart));
    const eIdx = Math.max(sIdx, Math.min(chgRecRows.length - 1, chgRecViewEnd));
    minTemp = 60; maxTemp = 25;
    minV = 4.6; maxV = 3.4;
    for (let i = sIdx; i <= eIdx; i++) {
      const r = chgRecRows[i];
      if (r.pwr > maxPwr) maxPwr = r.pwr;
      if (r.curr > maxCurr) maxCurr = r.curr;
      if (r.btemp > maxTemp) maxTemp = r.btemp;
      if (r.btemp < minTemp) minTemp = r.btemp;
      if (r.stemp > 0) {
        hasShell = true;
        if (r.stemp > maxTemp) maxTemp = r.stemp;
        if (r.stemp < minTemp) minTemp = r.stemp;
      }
      if (r.vbat > 2.5) {
        if (r.vbat < minV) minV = r.vbat;
        if (r.vbat > maxV) maxV = r.vbat;
      }
    }
    maxPwr = Math.ceil(maxPwr / 10) * 10;
    maxCurr = Math.ceil(maxCurr);
    maxTemp = Math.ceil((maxTemp + 2) / 5) * 5;
    minTemp = Math.max(15, Math.floor((minTemp - 2) / 5) * 5);
    minV = Math.max(3.2, Math.floor((minV - 0.1) * 10) / 10);
    maxV = Math.min(4.8, Math.ceil((maxV + 0.1) * 10) / 10);
    if (maxV - minV < 0.4) { minV = Math.max(3.2, minV - 0.2); maxV = Math.min(4.8, maxV + 0.2); }
  }

  /* 1. 功率 / 时间（叠加淡绿色电量参考线，复刻 Scene 视觉） */
  const socRef = {
    color: '#22c55e', min: 0, max: 100, width: 1.4, alpha: 0.55, dash: [4, 3],
    get: r => r.soc, fmt: v => `${Math.round(v)}%`,
  };
  chgRecDrawSubChart('chgRecCanvasPwr', 'chgRecBoxPwr', {
    showBands: true,
    rightAxis: socRef,
    series: [
      {
        color: '#ef4444', min: 0, max: maxPwr, width: 2.1,
        fill: true, fillTop: 'rgba(239,68,68,0.22)', fillBot: 'rgba(239,68,68,0.01)',
        get: r => r.pwr, fmt: v => `${Math.round(v)}W`,
      },
      socRef,
    ],
  });

  /* 2. 温度 / 时间（电芯 + 壳温双线） */
  chgRecDrawSubChart('chgRecCanvasTemp', 'chgRecBoxTemp', {
    showBands: false,
    series: [
      {
        color: '#f97316', min: minTemp, max: maxTemp, width: 2.0,
        fill: true, fillTop: 'rgba(249,115,22,0.18)', fillBot: 'rgba(249,115,22,0.01)',
        get: r => r.btemp, fmt: v => `${Math.round(v)}°`,
      },
      {
        color: '#06b6d4', min: minTemp, max: maxTemp, width: 1.7,
        ignoreZero: true, skip: !hasShell,
        get: r => r.stemp, fmt: v => `${Math.round(v)}°`,
      },
    ],
  });

  /* 3. 电流 & 电压 / 时间（双 Y 轴） */
  const vbatSeries = {
    color: '#8b5cf6', min: minV, max: maxV, width: 1.7,
    get: r => r.vbat, fmt: v => `${v.toFixed(1)}V`,
  };
  chgRecDrawSubChart('chgRecCanvasCurr', 'chgRecBoxCurr', {
    showBands: false,
    rightAxis: vbatSeries,
    series: [
      {
        color: '#3b82f6', min: 0, max: maxCurr, width: 2.0,
        fill: true, fillTop: 'rgba(59,130,246,0.18)', fillBot: 'rgba(59,130,246,0.01)',
        get: r => r.curr, fmt: v => `${v.toFixed(1)}A`,
      },
      vbatSeries,
    ],
  });
}

/* 保留原函数名 chgRecRenderSvg 以兼容既有调用，按当前模式分派分图/综合高分屏 Canvas 渲染 */
function chgRecRenderSvg() {
  if (chgRecViewMode === 'split') {
    chgRecRenderSplitCharts();
    return;
  }
  const cvs = $('chgRecCanvas');
  if (!cvs) return;
  const wrap = $('chgRecChartWrap');
  const rectW = wrap ? Math.round(wrap.getBoundingClientRect().width) : 0;
  const rectH = wrap ? Math.round(wrap.getBoundingClientRect().height) : 0;
  if (wrap && rectW <= 0) {
    requestAnimationFrame(() => {
      if (wrap.getBoundingClientRect().width > 0) chgRecRenderSvg();
    });
    return;
  }
  const cssW = Math.max(200, rectW || 340);
  const cssH = Math.max(200, rectH || 260);
  const dpr = Math.min(3, window.devicePixelRatio || 1);
  if (cvs.width !== Math.round(cssW * dpr) || cvs.height !== Math.round(cssH * dpr)) {
    cvs.width = Math.round(cssW * dpr);
    cvs.height = Math.round(cssH * dpr);
  }
  const ctx = cvs.getContext('2d');
  if (!ctx) return;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, cssW, cssH);

  const cs = getComputedStyle(document.documentElement);
  const colText = (cs.getPropertyValue('--md-on-surface-variant') || '#888').trim();
  const colGrid = (cs.getPropertyValue('--md-outline-variant') || 'rgba(128,128,128,0.25)').trim();
  const colPri  = (cs.getPropertyValue('--md-primary') || '#3b82f6').trim();

  if (!chgRecRows.length) {
    ctx.fillStyle = colText;
    ctx.font = '13px sans-serif';
    ctx.textAlign = 'center';
    ctx.fillText('暂无充电曲线数据', cssW / 2, cssH / 2);
    return;
  }

  const sIdx = Math.max(0, Math.min(chgRecRows.length - 1, chgRecViewStart));
  const eIdx = Math.max(sIdx, Math.min(chgRecRows.length - 1, chgRecViewEnd));
  const visCount = eIdx - sIdx + 1;

  const pad = { l: 2, r: 2, t: 16, b: 22 };
  const pw = cssW - pad.l - pad.r;
  const ph = cssH - pad.t - pad.b;
  chgRecPlotBox = { l: pad.l, r: pad.r, t: pad.t, b: pad.b, w: pw, h: ph };

  const xAt = (i) => pad.l + (visCount <= 1 ? pw / 2 : ((i - sIdx) / (visCount - 1)) * pw);

  for (let i = sIdx; i <= eIdx; i++) {
    const lim = chgRecRows[i].fasLim;
    let bg = '';
    if (lim === 1 || lim === 2 || lim === 3 || lim === 4) bg = 'rgba(245,158,11,0.13)';
    else if (lim === 5) bg = 'rgba(139,92,246,0.13)';
    else if (lim === 6) bg = 'rgba(239,68,68,0.15)';
    if (!bg) continue;
    const x0 = i === sIdx ? pad.l : (xAt(i - 1) + xAt(i)) / 2;
    const x1 = i === eIdx ? pad.l + pw : (xAt(i) + xAt(i + 1)) / 2;
    ctx.fillStyle = bg;
    ctx.fillRect(x0, pad.t, Math.max(1, x1 - x0), ph);
  }

  let maxPwr = 20, maxCurr = 2, maxTemp = 48, minTemp = 25;
  for (let i = sIdx; i <= eIdx; i++) {
    const r = chgRecRows[i];
    if (r.pwr > maxPwr) maxPwr = r.pwr;
    if (r.curr > maxCurr) maxCurr = r.curr;
    if (r.btemp > maxTemp) maxTemp = r.btemp;
    if (r.btemp < minTemp) minTemp = r.btemp;
  }
  maxPwr = Math.ceil(maxPwr / 10) * 10;
  maxCurr = Math.ceil(maxCurr);
  maxTemp = Math.ceil((maxTemp + 2) / 5) * 5;
  minTemp = Math.max(15, Math.floor((minTemp - 2) / 5) * 5);

  const defs = [
    { key: 'pwr',   color: '#ef4444', min: 0,       max: maxPwr,  unit: 'W', fill: true },
    { key: 'curr',  color: '#3b82f6', min: 0,       max: maxCurr, unit: 'A', fill: false },
    { key: 'vbat',  color: '#8b5cf6', min: 3.4,     max: 4.7,     unit: 'V', fill: false },
    { key: 'soc',   color: '#22c55e', min: 0,       max: 100,     unit: '%', fill: false },
    { key: 'btemp', color: '#f97316', min: minTemp, max: maxTemp, unit: '°', fill: false },
  ];

  const leftDef = chgRecMetrics.pwr ? defs[0] : (defs.find(d => chgRecMetrics[d.key]) || defs[0]);
  const rightDef = chgRecMetrics.btemp && leftDef.key !== 'btemp'
    ? defs[4]
    : (defs.find(d => chgRecMetrics[d.key] && d.key !== leftDef.key) || null);

  ctx.font = '10px sans-serif';
  ctx.lineWidth = 1;
  for (let g = 0; g <= 4; g++) {
    const frac = g / 4;
    const gy = pad.t + ph * (1 - frac);
    ctx.strokeStyle = colGrid;
    ctx.setLineDash([3, 3]);
    ctx.beginPath();
    ctx.moveTo(pad.l, gy);
    ctx.lineTo(pad.l + pw, gy);
    ctx.stroke();
    ctx.setLineDash([]);

    const lv = leftDef.min + (leftDef.max - leftDef.min) * frac;
    ctx.fillStyle = leftDef.color;
    ctx.textAlign = 'left';
    ctx.fillText(leftDef.unit === 'V' ? lv.toFixed(1) : `${Math.round(lv)}${leftDef.unit}`, pad.l + 3, gy - 3);

    if (rightDef) {
      const rv = rightDef.min + (rightDef.max - rightDef.min) * frac;
      ctx.fillStyle = rightDef.color;
      ctx.textAlign = 'right';
      ctx.fillText(rightDef.unit === 'V' ? rv.toFixed(1) : `${Math.round(rv)}${rightDef.unit}`, pad.l + pw - 3, gy - 3);
    }
  }

  ctx.fillStyle = colText;
  const xTicks = Math.min(5, visCount);
  for (let k = 0; k < xTicks; k++) {
    const ti = xTicks <= 1 ? sIdx : Math.round(sIdx + (k / (xTicks - 1)) * (eIdx - sIdx));
    const tx = xAt(ti);
    ctx.textAlign = k === 0 ? 'left' : (k === xTicks - 1 ? 'right' : 'center');
    ctx.fillText(chgRecFmtShortTime(chgRecRows[ti].ts), tx, cssH - 6);
  }

  defs.forEach(d => {
    if (!chgRecMetrics[d.key]) return;
    const span = Math.max(d.max - d.min, 0.001);
    const yAt = (v) => pad.t + ph - Math.max(0, Math.min(1, (v - d.min) / span)) * ph;

    ctx.beginPath();
    for (let i = sIdx; i <= eIdx; i++) {
      const px = xAt(i);
      const py = yAt(chgRecRows[i][d.key]);
      if (i === sIdx) ctx.moveTo(px, py);
      else ctx.lineTo(px, py);
    }
    ctx.strokeStyle = d.color;
    ctx.lineWidth = d.key === 'pwr' ? 2.2 : 1.8;
    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';
    ctx.stroke();

    if (d.fill && visCount >= 2) {
      ctx.lineTo(xAt(eIdx), pad.t + ph);
      ctx.lineTo(xAt(sIdx), pad.t + ph);
      ctx.closePath();
      const grad = ctx.createLinearGradient(0, pad.t, 0, pad.t + ph);
      grad.addColorStop(0, 'rgba(239,68,68,0.20)');
      grad.addColorStop(1, 'rgba(239,68,68,0.01)');
      ctx.fillStyle = grad;
      ctx.fill();
    }
  });

  if (chgRecSelectedIdx >= sIdx && chgRecSelectedIdx <= eIdx) {
    const sx = xAt(chgRecSelectedIdx);
    ctx.strokeStyle = colPri;
    ctx.lineWidth = 1.2;
    ctx.setLineDash([4, 3]);
    ctx.beginPath();
    ctx.moveTo(sx, pad.t);
    ctx.lineTo(sx, pad.t + ph);
    ctx.stroke();
    ctx.setLineDash([]);

    const r = chgRecRows[chgRecSelectedIdx];
    defs.forEach(d => {
      if (!chgRecMetrics[d.key]) return;
      const span = Math.max(d.max - d.min, 0.001);
      const sy = pad.t + ph - Math.max(0, Math.min(1, (r[d.key] - d.min) / span)) * ph;
      ctx.beginPath();
      ctx.arc(sx, sy, 4, 0, Math.PI * 2);
      ctx.fillStyle = d.color;
      ctx.fill();
      ctx.lineWidth = 1.5;
      ctx.strokeStyle = '#ffffff';
      ctx.stroke();
    });
  }
}

/* ==================== 通用自定义异步确认弹窗（替代原生 confirm） ==================== */
let _uiConfirmResolver = null;

function uiConfirm(message, title) {
  const modal = $('uiConfirmModal');
  if (!modal) return Promise.resolve(typeof confirm === 'function' ? confirm(message) : true);
  if (_uiConfirmResolver) {
    const prev = _uiConfirmResolver;
    _uiConfirmResolver = null;
    prev(false);
  }
  const tEl = $('uiConfirmTitle');
  const mEl = $('uiConfirmMsg');
  if (tEl) tEl.textContent = title || '确认操作';
  if (mEl) mEl.textContent = String(message || '');
  modal.classList.add('open');
  return new Promise(resolve => {
    _uiConfirmResolver = resolve;
  });
}

function uiConfirmResolve(ok) {
  const modal = $('uiConfirmModal');
  if (modal) modal.classList.remove('open');
  const fn = _uiConfirmResolver;
  _uiConfirmResolver = null;
  if (fn) fn(!!ok);
}

/* ==================== 充电记录前台 5s 静默轮询与切后台生命周期托管 ==================== */
let _chgRecPollTimer = null;
let _chgRecPollBusy = false;

async function chgRecPollTick() {
  if (_chgRecPollBusy || document.hidden || getActivePaneId() !== 'paneRecords') return;
  const modal = $('chgRecModal');
  if (modal && modal.classList.contains('open')) return;
  _chgRecPollBusy = true;
  try {
    const prevNewest = chgRecLastNewestSession;
    const prevActive = chgRecActiveSession;
    const prevCount = chgRecRows.length;
    const listRaw = await chgKsuExec(`sh "${CHG_CTL}" rec_list`).catch(() => '');
    const lines = String(listRaw || '').trim().split('\n').filter(l => l.includes('|'));
    if (!lines.length) return;
    const nextSessions = lines.map(l => {
      const [fn, t0, t1, cnt, maxp, s0, s1, proto] = l.split('|');
      return { fn, t0, t1, cnt, maxp, s0, s1, proto };
    });
    const newest = nextSessions[0].fn;
    const newestCnt = Number(nextSessions[0].cnt) || 0;
    const hasNewSession = !!(newest && newest !== prevNewest);
    const activeGrowing = (prevActive === newest && newestCnt !== prevCount);
    if (hasNewSession || activeGrowing) {
      chgRecSessions = nextSessions;
      if (hasNewSession) {
        chgRecActiveSession = newest;
        if (prevNewest) toast('检测到新充电记录，已自动切换');
      }
      chgRecLastNewestSession = newest;
      chgRecUpdateMetaBar();
      chgRecRenderModalList();
      const canInc = !hasNewSession && activeGrowing && newestCnt > prevCount;
      await chgRecLoadSession(chgRecActiveSession, !hasNewSession && activeGrowing, canInc);
    }
  } finally {
    _chgRecPollBusy = false;
  }
}

function chgRecStartPolling() {
  chgRecStopPolling();
  chgRecRefresh();
  _chgRecPollTimer = setInterval(chgRecPollTick, 5000);
}

function chgRecStopPolling() {
  if (_chgRecPollTimer) {
    clearInterval(_chgRecPollTimer);
    _chgRecPollTimer = null;
  }
}

/* 切后台/锁屏立即暂停所有前台轮询，回到前台按当前活动 Tab 自动恢复 */
document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    stopSensorPolling();
    chgStopPolling();
    chgRecStopPolling();
  } else {
    const p = getActivePaneId();
    if (p === 'paneFitting') startSensorPolling();
    else if (p === 'paneCharging') chgStartPolling();
    else if (p === 'paneRecords') chgRecStartPolling();
  }
});
