// SPDX-License-Identifier: GPL-3.0-only
import { chart, histogram } from "./charts.js";

const $ = id => document.getElementById(id);
const copy = structuredClone;
const names = { gc08a3: "后摄 GC08A3", hi846: "前摄 HI846" };
const modules = {
  ynr: "亮度降噪 · YNR",
  cnr: "色度降噪 · CNR",
  abf: "双边滤波 · ABF",
  ccr: "色度校正 · CCR",
  ee: "锐化 · EE",
  bpc: "坏点校正 · BPC",
  dm: "去马赛克 · DM",
  obc: "光学黑电平 · OBC",
};
const pages = {
  ae: "自动曝光",
  awb: "白平衡",
  color: "色彩校正",
  gamma: "伽马曲线",
  lens: "镜头与校准",
  noise: "降噪与锐化",
  compare: "实拍对比",
  json: "完整 JSON",
  diff: "校验与差异",
  device: "平板配置",
};
const editors = {
  ae: exposure,
  awb: whiteBalance,
  color,
  gamma,
  lens,
  noise,
  compare,
  json: jsonEditor,
  diff,
  device,
};
const sessions = {};
let sensor = "gc08a3",
  page = "ae",
  group = "ynr";
let fields,
  factory,
  target,
  token,
  status,
  busy = false,
  pendingStatus;
let drawPanel = () => {},
  connected = false,
  trialUntil = 0;
let preview = null;
const current = () => sessions[sensor];
const trim = tag => (tag ? tag.slice(0, 12) : "—");
const label = (name, text) => {
  $(name).textContent = text;
};

function element(tag, text, cls) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (cls) node.className = cls;
  return node;
}
function row(...nodes) {
  const div = element("div", undefined, "row");
  div.append(...nodes);
  return div;
}
function button(text, action, cls) {
  const b = element("button", text, cls);
  b.type = "button";
  b.addEventListener("click", run(action));
  return b;
}
function heading(title, ...controls) {
  const div = row(element("h2", title), ...controls);
  div.classList.add("between");
  return div;
}
function section(title, help, ...controls) {
  const block = element("section");
  block.append(heading(title, ...controls));
  if (help) block.append(element("p", help, "help"));
  $("editor").append(block);
  return block;
}
function notice(msg, kind = "") {
  label("message", msg);
  $("message").className = kind;
}
function run(fn) {
  return async event => {
    try {
      await fn(event);
    } catch (error) {
      notice(error.message, "error");
    }
  };
}
async function api(action, details = {}) {
  const resp = await fetch("/api", {
    method: "POST",
    headers: { "Content-Type": "application/json", "X-IQ-Session": token },
    body: JSON.stringify({ action, ...details }),
    signal: AbortSignal.timeout(45000),
  });
  const data = await resp.json();
  if (!resp.ok || data.error) throw new Error(data.error || "请求失败");
  return data;
}
function ask(title, detail, action) {
  label("confirm-title", title);
  label("confirm-detail", detail);
  label("confirm-btn", action);
  const dialog = $("confirm");
  dialog.returnValue = "back";
  return new Promise(resolve => {
    dialog.addEventListener("close", () => resolve(dialog.returnValue === "yes"), { once: true });
    dialog.showModal();
  });
}

function changes(a, b, path = "", result = []) {
  if (a === b) return result;
  if (!a || !b || typeof a !== "object" || typeof b !== "object" || Array.isArray(a) !== Array.isArray(b)) {
    result.push([path, a, b]);
    return result;
  }
  const keys = new Set([...Object.keys(a), ...Object.keys(b)]);
  for (const key of keys) {
    const p = Array.isArray(a) ? path + "[" + key + "]" : (path ? path + "." : "") + key;
    changes(a[key], b[key], p, result);
  }
  return result;
}
function saveUndo(s) {
  s.undo.push(copy(s.doc));
  if (s.undo.length > 40) s.undo.shift();
  s.redo.length = 0;
}
function edit(change, redraw = false) {
  const s = current();
  saveUndo(s);
  try {
    change(s.doc);
  } catch (error) {
    s.doc = s.undo.pop();
    render();
    throw error;
  }
  changed(s);
  if (redraw) render(true);
  else drawPanel();
}
function changed(s) {
  if (s.error && $("message").textContent === s.error) notice("正在校验 IQ…");
  s.version++;
  s.digest = null;
  s.error = null;
  s.changes = changes(s.original, s.doc);
  s.raw = null;
  clearTimeout(s.timer);
  s.timer = setTimeout(() => validate(s, false), 300);
  updateState();
}
async function validate(s, announce) {
  const rev = s.version;
  try {
    const data = await api("validate", { sensor: s.sensor, document: s.doc });
    if (s.version !== rev) return false;
    s.digest = data.digest;
    s.error = null;
    if (s === current() && s.raw == null && (announce || $("message").textContent === "正在校验 IQ…"))
      notice("C 版 redmiaiq 校验通过", "accent");
  } catch (error) {
    if (s.version !== rev) return false;
    s.error = error.message;
    s.digest = null;
    if (s === current() && s.raw == null) notice(error.message, "error");
  }
  if (s === current()) updateState();
  return Boolean(s.digest);
}
function history(undo) {
  const s = current();
  const source = undo ? s.undo : s.redo;
  if (!source.length) return;
  (undo ? s.redo : s.undo).push(s.doc);
  s.doc = source.pop();
  changed(s);
  render(true);
}
function loadDocument(s, doc, filename, tag) {
  s.doc = copy(doc);
  s.original = copy(doc);
  s.filename = filename;
  s.digest = tag;
  s.error = null;
  s.raw = null;
  s.version++;
  s.undo = [];
  s.redo = [];
  s.changes = [];
}
function updateState() {
  const s = current();
  if (!s) return;
  const checked = Boolean(s.digest) && s.raw == null;
  const online = target !== "offline" && connected;
  const synced = online && s.board && s.board.digest === status?.profiles?.[sensor];
  const testing = Boolean(status?.trial);
  const ownTrial = testing && status.trial === sensor && s.trialTag === status.trial_digest;
  const difference = s.changes.length;
  label("filename", s.filename + (difference ? "  •" : ""));
  label("count", difference ? String(difference) : "");
  label("edit-tag", s.raw != null ? "待应用" : s.error ? "校验失败" : s.digest ? trim(s.digest) : "校验中");
  label("board-tag", trim(online && status?.profiles?.[sensor]));
  label("frame-tag", trim(online && status?.frame?.sensor === sensor && status.frame.applied));
  label(
    "state",
    s.raw != null
      ? "JSON 尚未应用"
      : s.error
        ? "配置有误"
        : difference + " 处改动 · " + (checked ? "校验通过" : "校验中"),
  );
  $("state").className = s.error ? "error" : difference ? "warn" : "";
  $("undo").disabled = busy || !s.undo.length || s.raw != null;
  $("redo").disabled = busy || !s.redo.length || s.raw != null;
  $("open").disabled = busy;
  $("save").disabled = busy || !checked;
  $("validate").disabled = busy || s.raw != null;
  $("connection").disabled = busy || target === "offline";
  for (const b of document.querySelectorAll("[data-board]")) b.disabled = busy || !online;
  $("read").disabled = busy || target === "offline";
  $("trial").disabled = busy || !checked || !synced || testing || s.digest === s.board?.digest;
  $("deploy").disabled =
    busy ||
    !checked ||
    !synced ||
    s.digest === s.board?.digest ||
    (testing && (!ownTrial || s.trialTag !== s.digest));
  $("capture").disabled = busy || !online || testing;
  $("live-preview").disabled = busy || (!online && !preview);
  $("live-preview").setAttribute("aria-pressed", String(Boolean(preview)));
  label("live-preview", preview ? "停止预览" : "实时预览");
  if (preview) $("capture").disabled = true;
  $("preview").disabled = Boolean(preview) || (!s.images && $("capture").disabled);
  $("ab").disabled =
    busy || !checked || !synced || testing || Boolean(preview) || s.digest === s.board?.digest;
  for (const id of ["rollback", "factory-restore"]) {
    if ($(id)) $(id).disabled = busy || !synced || testing || (id === "rollback" && !s.board?.backup);
  }
  $("trial-state").hidden = !testing;
  $("cancel").disabled =
    busy || !online || !testing || sessions[status?.trial]?.trialTag !== status?.trial_digest;
  for (const el of document.querySelectorAll("[data-camera], [data-page]")) el.disabled = busy;
  if ($("panel-ab")) $("panel-ab").disabled = $("ab").disabled;
  if ($("panel-capture")) $("panel-capture").disabled = $("capture").disabled;
  if ($("panel-deploy")) $("panel-deploy").disabled = $("deploy").disabled;
  if ($("validation")) {
    label("validation", s.error || (checked ? "校验通过 · " + s.digest : "正在校验"));
    $("validation").className = s.error ? "error" : "accent";
  }
  countdown();
}
function countdown() {
  if (!status?.trial) return;
  label(
    "remaining",
    names[status.trial] + " 试调 · " + Math.max(0, Math.ceil((trialUntil - Date.now()) / 1000)) + " 秒",
  );
}
function metrics() {
  const s = current();
  const live = connected && status?.frame?.sensor === sensor ? status.frame : null;
  const frame = live || s.images?.original.frame;
  label("live", live ? "实时 · " + live.frame : frame ? "最近采集" : "等待采集");
  histogram($("histogram"), frame?.histogram);
  const list = $("metrics");
  list.replaceChildren();
  for (const [key, val] of [
    ["感光度", frame && "ISO " + frame.iso],
    [
      "曝光时间",
      frame && ((frame.exposure_lines * (sensor === "gc08a3" ? 13 : 3800 / 288)) / 1000).toFixed(2) + " ms",
    ],
    ["色温估计", frame && frame.cct + " K"],
    ["场景亮度", frame && (frame.lv / 10).toFixed(1) + " LV"],
    ["模拟增益", frame && (frame.analogue / 64).toFixed(2) + "×"],
    ["数字增益", frame && (frame.digital / 1024).toFixed(2) + "×"],
    ["目标亮度", frame?.target_luma != null && frame.target_luma.toFixed(1)],
    ["镜头阴影", frame && frame.lsc + " / 32"],
    ["对焦", sensor === "hi846" ? "固定" : frame && (frame.af_locked ? "已锁定 " : "搜索 ") + frame.focus],
  ]) {
    const box = element("div");
    box.append(element("dt", key), element("dd", val ?? "—"));
    list.append(box);
  }
}
function connection(ok) {
  connected = ok;
  $("connection").classList.toggle("online", ok);
  $("connection").querySelector("span").textContent = ok
    ? "平板在线"
    : target === "offline"
      ? "离线编辑"
      : "平板离线";
  label("host", target === "local" ? "本机" : target === "offline" ? "" : target);
  if (!ok) status = null;
  updateState();
  metrics();
}
async function refresh(announce = false) {
  if (target === "offline" || busy) return;
  if (pendingStatus) return pendingStatus;
  const before = status;
  pendingStatus = api("status")
    .then(data => {
      status = data;
      trialUntil = Date.now() + data.remaining_ms;
      connection(true);
      if (announce) notice("已连接 " + target, "accent");
      if (before?.trial && !status.trial && !busy && sessions[before.trial].trialTag) {
        sessions[before.trial].trialTag = null;
        notice("试调已结束，平板已恢复持久配置");
      }
      const s = current();
      if (!busy && s.board && s.board.digest !== data.profiles[sensor]) {
        notice("平板配置已变化。请到「平板配置」同步基准后再写入。", "warn");
      }
      if (!busy && data.errors[sensor]) notice("平板保留上次可用配置 · " + data.errors[sensor], "warn");
      if (page === "device" && before?.profiles?.[sensor] !== data.profiles[sensor]) render(true);
    })
    .catch(error => {
      connection(false);
      if (announce || before) notice(error.message, "error");
    })
    .finally(() => {
      pendingStatus = null;
    });
  return pendingStatus;
}
async function operation(message, task) {
  if (busy) return;
  busy = true;
  $("editor").inert = true;
  $("editor").setAttribute("aria-busy", "true");
  notice(message);
  updateState();
  try {
    await pendingStatus;
    await task();
  } finally {
    busy = false;
    $("editor").inert = false;
    $("editor").setAttribute("aria-busy", "false");
    updateState();
    await refresh();
  }
}

function slider(parent, key, object, path, min, max, suffix = "") {
  const line = element("div", undefined, "control");
  const title = element("label", key);
  const range = element("input");
  range.type = "range";
  range.min = min;
  range.max = max;
  range.value = object[path];
  range.setAttribute("aria-label", key + suffix);
  const field = number(object, path, min, max, key + "数值", v => {
    range.value = v;
  });
  range.oninput = () => {
    field.value = range.value;
  };
  range.onchange = () => field.dispatchEvent(new Event("change"));
  line.append(title, range, field);
  parent.append(line);
}
function number(object, key, min, max, title, after) {
  const input = element("input");
  input.type = "number";
  input.min = min;
  input.max = max;
  input.step = 1;
  input.required = true;
  input.value = object[key];
  input.title = title + " · " + min + " – " + max;
  input.setAttribute("aria-label", title);
  input.onchange = run(() => {
    const value = input.valueAsNumber;
    if (!input.validity.valid || !Number.isSafeInteger(value)) {
      input.value = object[key];
      throw new Error(input.title);
    }
    if (value === object[key]) return;
    edit(() => {
      object[key] = value;
    });
    if (after) after(value);
  });
  return input;
}
function scaled(object, key, scale, min, max, title, digits = 5) {
  const input = element("input");
  input.type = "number";
  input.min = min;
  input.max = max;
  input.step = "any";
  input.required = true;
  input.value = Number((object[key] / scale).toFixed(digits));
  input.title = title + " · " + min + " – " + max;
  input.setAttribute("aria-label", title);
  input.onchange = run(() => {
    const value = input.valueAsNumber;
    if (!input.validity.valid || !Number.isFinite(value) || value < min || value > max) {
      input.value = Number((object[key] / scale).toFixed(digits));
      throw new Error(input.title);
    }
    const raw = Math.round(value * scale);
    if (raw === object[key]) return;
    edit(() => {
      object[key] = raw;
    });
  });
  return input;
}
function checkBox(text, object, key, redraw = false) {
  const label = element("label", undefined, "row");
  const box = element("input");
  box.type = "checkbox";
  box.checked = object[key];
  box.onchange = () =>
    edit(() => {
      object[key] = box.checked;
    }, redraw);
  label.append(box, document.createTextNode(text));
  return label;
}
function select(choices, selected, handler, title) {
  const el = element("select");
  el.setAttribute("aria-label", title);
  for (const [key, text] of choices) el.append(new Option(text, key));
  el.value = selected;
  el.onchange = run(() => handler(el.value));
  return el;
}
function table(columns, lines, large = false) {
  const wrap = element("div", undefined, "scroll" + (large ? " large" : ""));
  const t = element("table");
  if (columns.length > 6) t.className = "wide";
  const head = t.createTHead().insertRow();
  columns.forEach(text => head.append(element("th", text)));
  const body = t.createTBody();
  lines.forEach(line => {
    const tr = body.insertRow();
    line.forEach(value => {
      const td = tr.insertCell();
      if (value instanceof Node) td.append(value);
      else td.textContent = value;
    });
  });
  wrap.append(t);
  return wrap;
}
function points(data, names, bounds, first = 0) {
  return table(
    ["#", ...names],
    data.map((values, i) => [
      i + first,
      ...values.map((_, j) => number(values, j, ...bounds[j], names[j] + " " + (i + first))),
    ]),
  );
}
function graph(parent, legends, options, getLines) {
  const legend = element("div", undefined, "legend");
  legends.forEach((text, i) => legend.append(element("span", text, ["green", "blue", "gold", "rose"][i])));
  const graph = element("div", undefined, "graph");
  const canvas = element("canvas", undefined, "chart");
  canvas.setAttribute("aria-label", legends.join("、"));
  graph.append(canvas);
  parent.append(legend, graph);
  let area;
  const draw = () => {
    area = chart(canvas, getLines(), options);
  };
  drawPanel = draw;
  return { canvas, geometry: () => area, draw };
}
function selectPoint(graph, fn) {
  graph.canvas.classList.add("editable");
  graph.canvas.onclick = e => {
    const g = graph.geometry();
    if (!g) return;
    fn(Math.max(0, Math.min(g.n - 1, Math.round(((e.offsetX - g.left) / g.span) * (g.n - 1)))));
  };
}
function exposure(s) {
  const ae = s.doc.ae;
  const program = ae.program;
  const curve = ae.curve;
  const block = section(
    "测光目标",
    curve
      ? "启用目标亮度曲线后，按曝光强度逐帧插值。下方固定目标作为无曲线配置的回退值。"
      : "按 RAW 绿色通道统计选择曝光档位，目标亮度的范围为 1–220。",
  );
  slider(block, curve ? "固定回退目标" : "目标亮度", ae, "target", 1, 220);
  slider(block, "最高 BV × 10", ae, "max_bv", -100, 200);
  let target = null;
  if (curve) {
    const targetBlock = section(
      "目标亮度曲线",
      "与 RKAIQ imx678 的动态目标亮度曲线同格式：横轴为曝光强度（秒 × 模拟增益 × ISP 数字增益），纵轴为目标亮度，点间线性插值。",
    );
    const options = { dots: true };
    const xs = () => curve.exp_level_us.map(v => v / 1e6);
    const ys = () => curve.setpoint_q8.map(v => v / 256);
    target = graph(targetBlock, ["目标亮度"], options, () => {
      options.yMax = Math.max(80, Math.ceil(Math.max(...ys()) / 20) * 20);
      options.xLabels = xs().map(v => Number(v.toPrecision(4)).toString());
      return [{ values: ys() }];
    });
    const remove = i => {
      curve.exp_level_us.splice(i, 1);
      curve.setpoint_q8.splice(i, 1);
    };
    const controls = curve.exp_level_us.map((_, i) => {
      const drop = button("删除", () => edit(() => remove(i), true), "link");
      drop.disabled = curve.exp_level_us.length <= 2;
      return [
        i + 1,
        scaled(curve.exp_level_us, i, 1e6, 0, 4096, "曝光强度 " + (i + 1), 8),
        scaled(curve.setpoint_q8, i, 256, 1, 255, "目标亮度 " + (i + 1), 3),
        drop,
      ];
    });
    targetBlock.append(
      table(["#", "曝光强度", "目标亮度", ""], controls),
      button("添加曲线点", () =>
        edit(() => {
          let index = 0;
          for (let i = 0; i < curve.exp_level_us.length - 1; ++i)
            if (curve.exp_level_us[i + 1] - curve.exp_level_us[i] >
                curve.exp_level_us[index + 1] - curve.exp_level_us[index])
              index = i;
          const x0 = curve.exp_level_us[index], x1 = curve.exp_level_us[index + 1];
          if (x1 - x0 < 2) throw new Error("相邻曝光强度之间没有空位");
          curve.exp_level_us.splice(index + 1, 0, Math.round((x0 + x1) / 2));
          curve.setpoint_q8.splice(index + 1, 0,
            Math.round((curve.setpoint_q8[index] + curve.setpoint_q8[index + 1]) / 2));
        }, true),
      ),
    );
  }
  const lines = section("曝光路线", null, element("small", program.length + " 档 · 50 Hz", "muted"));
  const options = { yMax: 100, marker: s.aeRow };
  const plot = graph(lines, ["快门 / 33 ms", "模拟增益 / 16×", "数字增益 / 2.5×"], options, () =>
    [33000, 16384, 2560].map((max, i) => ({
      values: program.map(r => (r[i] * 100) / max),
      fill: i === 0,
    })),
  );
  if (target) {
    const routes = plot.draw;
    drawPanel = () => {
      target.draw();
      routes();
    };
  }
  const rows = points(
    program,
    ["快门 (µs)", "模拟增益 (Q10)", "数字增益 (Q10)"],
    [
      [1, 33000],
      [1024, 16384],
      [1024, 2560],
    ],
  );
  const choose = (index, scroll) => {
    s.aeRow = index;
    options.marker = index;
    for (const tr of rows.querySelectorAll("tbody tr"))
      tr.classList.toggle("selected", tr.sectionRowIndex === index);
    const tr = rows.querySelector(".selected");
    if (scroll && tr)
      rows.scrollTop += tr.getBoundingClientRect().top - rows.getBoundingClientRect().top - 86;
    drawPanel();
  };
  selectPoint(plot, i => choose(i, true));
  rows.onfocusin = e => choose(e.target.closest("tr").sectionRowIndex, false);
  lines.append(element("p", "点曲线定位表格。各档曝光量须递增或相等，增益 1024 表示 1×。", "help"), rows);
  if (s.aeRow != null) choose(Math.min(s.aeRow, program.length - 1), true);
}
function whiteBalance(s) {
  const awb = s.doc.awb;
  const block = section("参考光源", "增益使用 Q9，512 表示 1×。色温从低到高排列。");
  block.append(checkBox("应用本机 EEPROM 白平衡校准", awb, "calibrate"));
  const g = graph(block, ["红增益", "绿增益", "蓝增益"], { yMax: 2048, xLabels: awb.cct, dots: true }, () =>
    ["#fb9090", "#67e2c4", "#8bb5ff"].map((color, index) => ({
      color,
      values: awb.illuminants.map(row => row[index]),
    })),
  );
  const legend = g.canvas.parentElement.previousElementSibling;
  ["rose", "green", "blue"].forEach((c, i) => {
    legend.children[i].className = c;
  });
  block.append(element("div", undefined, "temp"));
  const deleteRow = i => {
    awb.cct.splice(i, 1);
    awb.illuminants.splice(i, 1);
  };
  const controls = awb.illuminants.map((light, i) => {
    const remove = button("删除", () => edit(() => deleteRow(i), true), "link");
    remove.disabled = awb.cct.length <= 2;
    return [
      i + 1,
      number(awb.cct, i, 1000, 15000, "色温 K"),
      ...light.map((_, j) => number(light, j, 256, 2048, "RGB"[j] + " 增益 " + (i + 1))),
      remove,
    ];
  });
  block.append(table(["光源", "色温 K", "R", "G", "B", ""], controls));
  const add = button("添加光源", () =>
    edit(() => {
      let index = 0;
      for (let i = 0; i < awb.cct.length - 1; ++i) {
        if (awb.cct[i + 1] - awb.cct[i] > awb.cct[index + 1] - awb.cct[index]) index = i;
      }
      const a = awb.illuminants[index],
        b = awb.illuminants[index + 1];
      if (awb.cct[index + 1] - awb.cct[index] < 2) throw new Error("相邻色温间没有空位");
      awb.illuminants.splice(
        index + 1,
        0,
        a.map((v, j) => Math.round((v + b[j]) / 2)),
      );
      awb.cct.splice(index + 1, 0, Math.round((awb.cct[index] + awb.cct[index + 1]) / 2));
    }, true),
  );
  add.disabled = awb.cct.length >= 32;
  block.append(add);
}
function color(s) {
  const ccm = s.doc.ccm;
  const block = section(
    "色彩矩阵",
    "Q9 系数，单位矩阵对角线为 512。自动模式根据两侧光源、场景亮度与帧历史计算。",
  );
  block.append(checkBox("自动匹配光源与亮度", ccm, "auto", true));
  if (ccm.auto) {
    const choose = row();
    const choices = [["base", "通用矩阵"], ...ccm.overrides.map((v, i) => [String(i), "LV " + v.lv / 10])];
    const light = select(
      ccm.illuminants.map((v, i) => [i, "光源 " + (i + 1) + " · " + v.join(" / ")]),
      s.lamp,
      value => {
        s.lamp = Number(value);
        render(true);
      },
      "CCM 光源",
    );
    if (!choices.some(([k]) => k === s.bank)) s.bank = "base";
    choose.append(
      select(
        choices,
        s.bank,
        value => {
          s.bank = value;
          render(true);
        },
        "亮度分档",
      ),
      light,
    );
    block.append(choose);
  }
  const matrix = ccm.auto
    ? (s.bank === "base" ? ccm : ccm.overrides[Number(s.bank)]).matrices[s.lamp]
    : ccm.matrix;
  const grid = element("div", undefined, "matrix");
  const sums = element("small", "", "muted");
  function sum() {
    const totals = [0, 3, 6].map(i => matrix[i] + matrix[i + 1] + matrix[i + 2]);
    sums.textContent = "行和   " + totals.join("   /   ");
  }
  matrix.forEach((v, i) => {
    const n = number(
      matrix,
      i,
      -4096,
      4095,
      "矩阵 " + (Math.floor(i / 3) + 1) + " 行 " + ((i % 3) + 1) + " 列",
      sum,
    );
    if (i % 4 === 0) n.className = "positive";
    if (i % 4 === 0 && ccm.auto) {
      n.disabled = true;
      n.title = "自动模式下实际对角线由各行其余两项计算";
    }
    grid.append(n);
  });
  sum();
  block.append(
    grid,
    row(
      sums,
      button(
        "按行归一",
        () =>
          edit(() => {
            for (let i = 0; i < 3; i++) {
              const v = 512 - matrix[3 * i + ((i + 1) % 3)] - matrix[3 * i + ((i + 2) % 3)];
              if (v < -4096 || v > 4095) throw new Error("归一后系数越界");
              matrix[4 * i] = v;
            }
          }, true),
        "link",
      ),
    ),
  );
  if (ccm.auto) {
    const profile = section("插值与平滑", "依次为当前矩阵、上一帧和上两帧的权重。");
    profile.append(row(...ccm.weights.map((_, i) => number(ccm.weights, i, i ? 0 : 1, 255, "帧权重 " + i))));
    const bounds = [
      [256, 2048],
      [512, 512],
      [256, 2048],
    ];
    profile.append(points(ccm.illuminants, ["R", "G", "B"], bounds, 1));
  }
  const hlr = s.doc.hlr;
  const hlrBlock = section("高光恢复 · HLR", "每组按场景亮度与色温选择，保护强度限制为 0–7。");
  hlrBlock.append(
    table(
      ["色温", "LV", "蓝色保护", "红色保护", "强度"],
      hlr.grid.map((v, i) => [
        hlr.cct[Math.floor(i / 4)] + " K",
        hlr.lv[i % 4] / 10,
        ...v.map((_, j) => number(v, j, 0, j === 2 ? 7 : 31, "HLR " + i + " / " + j)),
      ]),
    ),
  );
}
function gamma(s) {
  const values = s.doc.gamma;
  const block = section("GGM 映射", "拖动曲线调整亮度，或在下方逐点编辑。输出范围为 0–1023，保持单调递增。");
  const g = graph(block, ["编辑中", "载入原稿"], { yMax: 1023 }, () => [
    { values, fill: true },
    { values: s.original.gamma, reference: true },
  ]);
  const write = (i, v) => {
    values[i] = v;
    for (let j = i - 1; j >= 0 && values[j] > v; j--) values[j] = v;
    for (let j = i + 1; j < values.length && values[j] < v; j++) values[j] = v;
  };
  let last = null;
  function drag(e) {
    const geo = g.geometry();
    const x = Math.round(Math.max(0, Math.min(1, (e.offsetX - geo.left) / geo.span)) * (geo.n - 1));
    const y = Math.round(Math.max(0, Math.min(1, (geo.bottom - e.offsetY) / (geo.bottom - 10))) * geo.yMax);
    if (last) {
      const n = Math.abs(x - last.x);
      for (let i = 1; i < n; i++)
        write(last.x + i * Math.sign(x - last.x), Math.round(last.y + ((y - last.y) * i) / n));
    }
    write(x, y);
    last = { x, y };
    drawPanel();
  }
  g.canvas.classList.add("editable");
  g.canvas.onpointerdown = e => {
    if (last || e.button !== 0) return;
    g.canvas.setPointerCapture(e.pointerId);
    saveUndo(s);
    drag(e);
  };
  g.canvas.onpointermove = e => {
    if (last && g.canvas.hasPointerCapture(e.pointerId)) drag(e);
  };
  g.canvas.onlostpointercapture = () => {
    if (last) {
      last = null;
      changed(s);
      render(true);
    }
  };
  block.append(
    row(
      button("恢复载入曲线", () =>
        edit(() => {
          s.doc.gamma = copy(s.original.gamma);
        }, true),
      ),
      button("输出 −10%", () =>
        edit(
          () =>
            values.forEach((v, i) => {
              values[i] = Math.round(v * 0.9);
            }),
          true,
        ),
      ),
      button("输出 +10%", () =>
        edit(
          () =>
            values.forEach((v, i) => {
              values[i] = Math.min(1023, Math.round(v * 1.1));
            }),
          true,
        ),
      ),
    ),
  );
  const tableBox = section("曲线采样点", null, element("small", "192 点", "muted"));
  tableBox.append(
    table(
      ["起点", "+0", "+1", "+2", "+3", "+4", "+5", "+6", "+7"],
      Array.from({ length: 24 }, (_, i) => [
        8 * i,
        ...Array.from({ length: 8 }, (_, j) => number(values, 8 * i + j, 0, 1023, "GGM " + (8 * i + j))),
      ]),
    ),
  );
}

function lens(s) {
  const doc = s.doc;
  const block = section(
    "镜头阴影校正",
    "使用当前镜头 EEPROM 的 15 × 15 四通道网格。32 为完整强度，0 关闭校正。",
  );
  block.append(
    row(
      element("span", "校准来源"),
      select(
        [
          ["eeprom", "模组 EEPROM"],
          ["off", "关闭"],
        ],
        doc.lsc.source,
        value =>
          edit(() => {
            doc.lsc.source = value;
          }, true),
        "阴影校准来源",
      ),
    ),
  );
  if (doc.lsc.source === "eeprom") slider(block, "LSC 强度", doc.lsc, "ratio", 0, 32);
  const black = section("黑电平 · RAW8", "下表为八档 ISO 的逐通道修正量，单位为 1/16 个 RAW8 码值。");
  slider(black, "基础黑电平", doc, "black", 0, 63);
  black.append(
    table(
      ["ISO", "R", "Gr", "Gb", "B"],
      doc.black_delta.map((d, i) => [
        doc.iso[i],
        ...d.map((_, j) => number(d, j, -16, 16, "ISO " + doc.iso[i] + " 通道 " + j)),
      ]),
    ),
  );
  if (s.sensor === "hi846") {
    section("前摄为固定焦距", "HI846 没有对焦马达。");
  } else {
    const focus = section("后摄对焦 · CN3927AF", "17 个马达位置须严格递增，取值 214–420。");
    const vals = doc.af.positions;
    graph(focus, ["马达位置"], { yMax: 420, dots: true }, () => [{ values: vals }]);
    const group = element("div", undefined, "inline-num");
    vals.forEach((_, i) => group.append(number(vals, i, 214, 420, "对焦位置 " + (i + 1))));
    focus.append(group);
  }
}
function noise(s) {
  const doc = s.doc;
  const top = section("ISO 灵敏度轴", "八个节点共用于各模块。常数可展开为八档曲线。");
  const knots = element("div", undefined, "inline-num");
  doc.iso.forEach((_, i) => knots.append(number(doc.iso, i, 1, 102400, "ISO " + i, () => render(true))));
  top.append(knots, checkBox("根据控制点自动计算 53 个斜率", doc, "auto_slopes", true));
  const selectGroup = select(
    Object.entries(modules),
    group,
    value => {
      group = value;
      s.field = null;
      s.filter = "";
      render(true);
    },
    "ISP 模块",
  );
  const block = section("系数调校", null, selectGroup);
  const filter = element("input");
  filter.type = "search";
  filter.placeholder = "搜索字段名";
  filter.setAttribute("aria-label", filter.placeholder);
  filter.value = s.filter || "";
  const fieldList = element("select");
  fieldList.setAttribute("aria-label", "系数字段");
  const fieldArea = element("div", undefined, "stack");
  const selector = row(filter, fieldList);
  block.append(selector, fieldArea);
  function show() {
    fieldArea.replaceChildren();
    const field = fieldList.value;
    if (!field) {
      fieldArea.append(element("p", "没有匹配的字段", "help"));
      drawPanel = () => {};
      return;
    }
    s.field = field;
    const [word, bit, width] = fields[group][field];
    const max = 2 ** width - 1;
    const key = doc[group][field];
    const previous = s.original[group][field];
    const series = v => (Array.isArray(v) ? v : doc.iso.map(() => v));
    const computed = doc.auto_slopes && fields.derived.includes(field);
    fieldArea.append(
      element("code", field),
      element("p", "字 " + word + " · 起始位 " + bit + " · " + width + " 位 · 0–" + max, "help"),
    );
    if (computed) fieldArea.append(element("p", "斜率由控制点推导。关闭自动计算后可手动设置。", "warn"));
    const curve = graph(
      fieldArea,
      ["编辑中", "载入原稿"],
      { yMax: max, xLabels: doc.iso, dots: true },
      () => [
        { values: series(doc[group][field]), fill: true },
        { values: series(previous), reference: true },
      ],
    );
    const inputs = element("div", undefined, "inline-num");
    const toggle = button(Array.isArray(key) ? "取首档为常数" : "展开八档", () =>
      edit(() => {
        doc[group][field] = Array.isArray(key) ? key[0] : series(key);
      }, true),
    );
    toggle.disabled = computed;
    if (Array.isArray(key)) {
      key.forEach((_, i) => {
        const input = number(key, i, 0, max, "ISO " + doc.iso[i]);
        input.disabled = computed;
        inputs.append(input);
      });
      selectPoint(curve, i => inputs.children[i]?.focus());
    } else {
      const input = number(doc[group], field, 0, max, field);
      input.disabled = computed;
      inputs.append(input);
    }
    fieldArea.append(
      inputs,
      row(
        toggle,
        button("恢复原值", () =>
          edit(() => {
            doc[group][field] = copy(previous);
          }, true),
        ),
      ),
    );
    drawPanel();
  }
  function populate() {
    fieldList.replaceChildren();
    const list = Object.keys(fields[group]).filter(k =>
      k.toLowerCase().includes(filter.value.trim().toLowerCase()),
    );
    for (const name of list) fieldList.append(new Option(name, name));
    if (list.includes(s.field)) fieldList.value = s.field;
    show();
  }
  filter.oninput = () => {
    s.filter = filter.value;
    populate();
  };
  fieldList.onchange = show;
  populate();
  if (group === "ynr") {
    const lut = section("亮度降噪 LUT", "每个字分为两个半字，各有三个 5 位系数。");
    const selected = Math.min(s.lut, doc.ynr_lut.length - 1);
    const axis = select(
      doc.ynr_lut.map((_, i) => [i, doc.ynr_lut.length === 1 ? "全 ISO" : "ISO " + doc.iso[i]]),
      selected,
      v => {
        s.lut = Number(v);
        render(true);
      },
      "YNR LUT 档位",
    );
    const values = doc.ynr_lut[selected];
    const expand = button(doc.ynr_lut.length === 1 ? "展开八档" : "全档采用当前表", () =>
      edit(() => {
        doc.ynr_lut = doc.ynr_lut.length === 1 ? doc.iso.map(() => copy(values)) : [copy(values)];
        s.lut = 0;
      }, true),
    );
    lut.append(row(axis, expand));
    const shifts = [0, 5, 10, 16, 21, 26];
    const rows = values.map((v, i) => [
      i,
      ...shifts.map((shift, j) => {
        const input = element("input");
        input.type = "number";
        input.min = 0;
        input.max = 31;
        input.required = true;
        input.value = (v >>> shift) & 31;
        input.setAttribute("aria-label", "LUT " + i + " / " + j);
        input.onchange = run(() => {
          if (!input.validity.valid) {
            input.value = (values[i] >>> shift) & 31;
            throw new Error("LUT 只接受 0–31 的整数");
          }
          edit(() => {
            values[i] = (values[i] & ~(31 << shift)) | (input.valueAsNumber << shift);
          });
        });
        return input;
      }),
    ]);
    lut.append(table(["字", "L0", "L1", "L2", "H0", "H1", "H2"], rows));
  }
}
function view(image) {
  $("viewer").querySelector("img").src = "data:image/jpeg;base64," + image.image;
  $("viewer").showModal();
}
function showPreview(s) {
  if (preview) return;
  const original = s.images?.original;
  $("still").hidden = !original;
  if (original) $("still").src = "data:image/jpeg;base64," + original.image;
  else $("still").removeAttribute("src");
  $("preview").setAttribute("aria-label", original ? "查看最近一次原图" : "采集当前画面");
  label("capture-id", original ? "帧 " + original.frame.frame : "");
}

function stopPreview() {
  if (!preview) return;
  const session = preview;
  preview = null;
  session.controller.abort();
  if (session.url) URL.revokeObjectURL(session.url);
  $("preview").classList.remove("live");
  showPreview(current());
  updateState();
}

async function togglePreview() {
  if (preview) {
    stopPreview();
    notice("已停止预览");
    return;
  }
  const session = { controller: new AbortController() };
  preview = session;
  $("preview").classList.add("live");
  $("still").hidden = true;
  $("preview").disabled = true;
  label("capture-id", "正在启动 " + names[sensor] + "…");
  updateState();
  try {
    const resp = await fetch("/preview", {
      method: "POST",
      headers: { "Content-Type": "application/json", "X-IQ-Session": token },
      body: JSON.stringify({ sensor }),
      signal: session.controller.signal,
    });
    if (!resp.ok) throw new Error((await resp.json()).error);
    const reader = resp.body.getReader();
    let data = new Uint8Array();
    if (preview !== session) return;
    label("capture-id", "816 × 612 · 8 fps");
    notice("正在预览 " + names[sensor], "accent");
    while (preview === session) {
      const chunk = await reader.read();
      if (chunk.done) throw new Error("平板已停止视频流");
      if (preview !== session) return;
      const buf = new Uint8Array(data.length + chunk.value.length);
      buf.set(data);
      buf.set(chunk.value, data.length);
      data = buf;
      while (data.length >= 4) {
        const size = new DataView(data.buffer, data.byteOffset, 4).getUint32(0);
        if (!size || size > 2 * 1024 * 1024) throw new Error("预览包长度异常");
        if (data.length < 4 + size) break;
        const url = URL.createObjectURL(new Blob([data.subarray(4, 4 + size)], { type: "image/jpeg" }));
        $("still").src = url;
        $("still").hidden = false;
        if (session.url) URL.revokeObjectURL(session.url);
        session.url = url;
        data = data.subarray(4 + size);
      }
    }
  } catch (error) {
    if (error.name !== "AbortError") throw error;
  } finally {
    if (preview === session) stopPreview();
  }
}
function compare(s) {
  const captureButton = button("采集一帧", () => acquire(false));
  const compareButton = button("实拍 A/B", () => acquire(true), "outline");
  captureButton.id = "panel-capture";
  compareButton.id = "panel-ab";
  const block = section(
    "同一条视频流",
    "从平板采集当前配置及编辑后配置各一帧。结束后核对恢复摘要。请关闭相机应用，保持镜头和光线稳定。",
  );
  block.append(row(captureButton, compareButton));
  if (!s.images) return;
  const pair = element("div", undefined, "grid-2");
  const columns = [];
  for (const [key, title] of [
    ["original", "A · 平板配置"],
    ["trial", "B · 试调配置"],
  ]) {
    const image = s.images[key];
    if (!image) continue;
    columns.push(image);
    const fig = element("figure");
    const photo = button("", () => view(image), "photo");
    const img = element("img");
    img.alt = title;
    img.src = "data:image/jpeg;base64," + image.image;
    photo.append(img);
    fig.append(
      photo,
      element("figcaption", title),
      element("small", trim(image.frame.applied) + " · 帧 " + image.frame.frame),
    );
    pair.append(fig);
  }
  block.append(pair);
  const rows = [
    ["输出平均 Y", i => i.mean],
    ["感光度", i => i.frame.iso],
    ["曝光行数", i => i.frame.exposure_lines],
    ["目标亮度", i => i.frame.target_luma != null ? i.frame.target_luma.toFixed(1) : "—"],
    ["白平衡 Q9", i => i.frame.wb.join(" / ")],
    ["色温估计", i => i.frame.cct + " K"],
    ["LSC", i => i.frame.lsc + " / 32"],
    ["HLR", i => i.frame.hlr.join(" / ")],
    ["对焦位置", i => i.frame.focus || "固定"],
    ["校准", i => (i.frame.calibration === 3 ? "AWB + LSC" : "校准缺失")],
  ];
  block.append(
    table(
      ["指标", ...columns.map((_, i) => (i ? "B" : "A"))],
      rows.map(([n, get]) => [n, ...columns.map(get)]),
    ),
  );
  if (s.images.restored) block.append(element("p", "已恢复平板配置 · " + trim(s.images.restored), "accent"));
  block.append(
    button("清除本次图像", () => {
      s.images = null;
      render(true);
    }),
  );
}
function jsonEditor(s) {
  const block = section(
    "编辑 IQ 文件",
    "应用后将通过 C 版校验器。重复键、非法数值、错误镜头和未知字段会被拒绝。",
  );
  const box = element("textarea");
  box.id = "raw";
  box.spellcheck = false;
  box.wrap = "off";
  box.setAttribute("aria-label", "完整 JSON");
  box.value = s.raw ?? JSON.stringify(s.doc, null, 2);
  box.oninput = () => {
    s.raw = box.value;
    box.classList.remove("bad");
    updateState();
  };
  const apply = button(
    "校验并应用",
    async () => {
      const rev = box.value;
      try {
        const result = await api("parse", { text: rev, sensor: s.sensor });
        if (rev !== box.value || s !== current() || page !== "json") return;
        edit(() => {
          s.doc = result.document;
        }, true);
        notice("已应用 JSON，尚未写入平板", "accent");
      } catch (err) {
        box.classList.add("bad");
        throw err;
      }
    },
    "outline",
  );
  const clear = button("丢弃文本更改", () => {
    s.raw = null;
    render(true);
    notice("已还原到当前编辑配置");
  });
  block.append(box, row(apply, clear));
}
function diff(s) {
  const block = section("IQ 校验");
  const report = element("code");
  report.id = "validation";
  block.append(
    report,
    button("重新校验", () => validate(s, true)),
  );
  const diffs = section(
    "与载入原稿对比",
    null,
    button("恢复原稿", () =>
      edit(() => {
        s.doc = copy(s.original);
      }, true),
    ),
  );
  if (!s.changes.length) {
    diffs.append(element("p", "当前配置与载入原稿一致。", "help"));
    return;
  }
  const show = v => (v === undefined ? "—" : JSON.stringify(v));
  const lines = s.changes.slice(0, 500).map(([path, a, b]) => [path, show(a), show(b)]);
  diffs.append(table(["字段", "原值", "编辑值"], lines, true));
  if (s.changes.length > 500)
    diffs.append(element("p", "显示前 500 处改动，共 " + s.changes.length + " 处。", "help"));
}
function device(s) {
  const block = section(
    "配置与版本",
    "读取可载入平板配置。同步基准只更新部署所需的版本摘要，保留当前编辑内容。",
  );
  block.id = "device";
  for (const [name, tag] of [
    ["编辑中的 IQ", s.digest],
    ["平板当前版本", status?.profiles?.[sensor]],
    ["已读取的基准", s.board?.digest],
    ["出厂版本", s.factoryDigest],
  ]) {
    const l = element("div", undefined, "stack");
    l.append(element("h3", name), element("code", tag || "尚未读取"));
    block.append(l);
  }
  const sync = button("同步平板基准", () => readBoard(false));
  sync.disabled = target === "offline";
  block.append(
    row(
      sync,
      button("载入本地出厂值", () =>
        edit(() => {
          s.doc = copy(factory[sensor]);
        }, true),
      ),
    ),
  );
  const publish = section(
    "写入与恢复",
    "部署时自动保存上一版。若平板配置已被其他会话修改，需要重新同步并核对差异。",
  );
  const write = button("备份并部署", () => mutate("deploy"), "primary");
  const undo = button("恢复上一版", () => mutate("rollback"));
  const reset = button("恢复出厂配置", () => mutate("factory"));
  write.id = "panel-deploy";
  undo.id = "rollback";
  reset.id = "factory-restore";
  publish.append(row(write, undo, reset));
  if (s.board) {
    const list = changes(s.board.document, s.doc);
    publish.append(
      element(
        "p",
        "与平板基准相差 " + list.length + " 项 · " + (s.board.backup ? "有上一版备份" : "暂无上一版备份"),
        "help",
      ),
    );
    if (list.length)
      publish.append(
        table(
          ["字段", "平板", "待部署"],
          list.slice(0, 500).map(([key, a, b]) => [key, JSON.stringify(a) ?? "—", JSON.stringify(b) ?? "—"]),
        ),
      );
  }
}

function render(keepScroll = false) {
  const editor = $("editor");
  const oldScroll = keepScroll ? editor.scrollTop : 0;
  const scrolls = keepScroll
    ? [...editor.querySelectorAll(".scroll")].map(el => [el.scrollTop, el.scrollLeft])
    : [];
  const s = current();
  drawPanel = () => {};
  for (const b of document.querySelectorAll("[data-camera]"))
    b.setAttribute("aria-pressed", String(b.dataset.camera === sensor));
  for (const b of document.querySelectorAll("[data-page]")) {
    if (b.dataset.page === page) b.setAttribute("aria-current", "page");
    else b.removeAttribute("aria-current");
  }
  const title = element("div", undefined, "title");
  title.append(
    element("h1", pages[page]),
    element("small", s.sensor.toUpperCase() + "  /  " + s.doc.mode.replace("x", " × ")),
  );
  editor.replaceChildren(title);
  editors[page](s);
  drawPanel();
  editor.scrollTop = oldScroll;
  if (keepScroll)
    [...editor.querySelectorAll(".scroll")].forEach((el, i) => {
      if (scrolls[i]) [el.scrollTop, el.scrollLeft] = scrolls[i];
    });
  showPreview(s);
  metrics();
  updateState();
}
async function navigate(nextSensor, nextPage) {
  const s = current();
  if (s.raw != null && page === "json" && (nextPage !== "json" || nextSensor !== sensor)) {
    if (!(await ask("丢弃未应用的 JSON？", "当前文本尚未校验。关闭编辑器会放弃这段文本。", "丢弃文本")))
      return;
    s.raw = null;
  }
  if (nextSensor !== sensor) stopPreview();
  sensor = nextSensor;
  page = nextPage;
  render();
  if (!current().digest && !current().error) validate(current(), false);
  if (window.innerWidth <= 760) {
    document.querySelector("[aria-current=page]").scrollIntoView({ block: "nearest", inline: "nearest" });
    $("editor").scrollIntoView({ block: "start" });
  }
}
function assertBase(s) {
  if (!s.board || s.board.digest !== status?.profiles?.[s.sensor]) throw new Error("请先同步平板基准");
  return s.board.digest;
}
async function readBoard(load) {
  const s = current();
  if (load && (s.changes.length || s.raw != null || s.digest !== status?.profiles?.[sensor])) {
    if (
      !(await ask(
        "载入平板上的 IQ？",
        names[sensor] + " 的本地编辑将被替换。仅更新版本摘要可使用「同步平板基准」。",
        "载入配置",
      ))
    )
      return;
  }
  await operation("正在读取平板配置…", async () => {
    const data = await api("read", { sensor });
    s.board = data;
    if (load) loadDocument(s, data.document, sensor + ".json", data.digest);
    render();
    notice(load ? "已载入平板配置" : "已同步平板基准，当前编辑已保留", "accent");
  });
}
async function mutate(action) {
  const s = current();
  const expected = assertBase(s);
  const changesPending = changes(s.board.document, s.doc).length;
  const verb = { deploy: "备份并部署", factory: "恢复出厂配置", rollback: "恢复上一版" }[action];
  if (action === "deploy" && !changesPending && !status?.trial) {
    notice("当前 IQ 与平板一致，无需重新部署");
    return;
  }
  if (action === "deploy" && !(await validate(s, true))) return;
  const detail =
    action === "deploy"
      ? "将写入 " +
        changesPending +
        " 处改动。原配置将作为上一版备份。\n" +
        trim(expected) +
        " → " +
        trim(s.digest)
      : "将更新平板配置并重新载入编辑器。当前持久配置会备份为上一版。";
  if (!(await ask(verb + "？", names[sensor] + "\n" + detail, verb))) return;
  await operation("正在更新并回读配置…", async () => {
    const data = await api(action, {
      sensor,
      expected,
      confirm: action,
      document: action === "deploy" ? s.doc : undefined,
    });
    s.board = data;
    s.trialTag = null;
    s.images = null;
    loadDocument(s, data.document, sensor + ".json", data.digest);
    render(true);
    notice(verb + "完成，已核对回读摘要 " + trim(data.digest), "accent");
  });
}
async function startTrial() {
  const s = current();
  const expected = assertBase(s);
  if (s.digest === expected) throw new Error("请先调整一个参数");
  await operation("正在向 redmiaiq 提交试调参数…", async () => {
    const reply = await api("trial", { sensor, document: s.doc, expected });
    s.trialTag = reply.digest;
    notice("试调生效。30 秒后自动恢复。", "accent");
  });
}
async function stopTrial() {
  const name = status.trial;
  const expected = sessions[name].trialTag;
  await operation("正在结束试调…", async () => {
    await api("cancel", { sensor: name, expected });
    sessions[name].trialTag = null;
    notice("已结束试调", "accent");
  });
}
async function acquire(pair) {
  const s = current();
  const expected = pair ? assertBase(s) : status?.profiles?.[sensor];
  if (!expected) throw new Error("平板尚未连接");
  await operation(pair ? "正在同一条视频流上采集 A/B，约需 7 秒…" : "正在预热传感器并采集一帧…", async () => {
    s.images = await api(pair ? "compare" : "capture", {
      sensor,
      expected,
      document: pair ? s.doc : undefined,
    });
    if (pair) page = "compare";
    render(!pair);
    notice(pair ? "A/B 对照完成，已核对平板配置恢复" : "已采集 " + names[sensor] + " 的当前画面", "accent");
  });
}
async function openFile(event) {
  const file = event.target.files[0];
  event.target.value = "";
  if (!file) return;
  if (file.size > 1024 * 1024) throw new Error("文件超过 1 MiB");
  const reply = await api("parse", { text: await file.text() });
  const next = reply.document.sensor,
    s = sessions[next];
  if (
    (s.changes.length || s.raw != null) &&
    !(await ask("替换编辑内容？", names[next] + " 有未导出的改动。", "打开文件"))
  )
    return;
  loadDocument(s, reply.document, file.name, reply.digest);
  if (sensor !== next) stopPreview();
  sensor = next;
  render();
  notice("已打开 " + file.name + "，校验通过", "accent");
}
function download(s) {
  const save = JSON.stringify(s.doc, null, 2) + "\n";
  const data = new Blob([save.length < 131072 ? save : JSON.stringify(s.doc) + "\n"], {
    type: "application/json",
  });
  const a = element("a");
  a.href = URL.createObjectURL(data);
  a.download = s.sensor + ".json";
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  notice("已导出 " + a.download);
}
function wire() {
  for (const b of document.querySelectorAll("[data-page]"))
    b.onclick = run(() => navigate(sensor, b.dataset.page));
  for (const b of document.querySelectorAll("[data-camera]"))
    b.onclick = run(() => navigate(b.dataset.camera, page));
  $("connection").onclick = run(async () => {
    await refresh(true);
    if (connected && !current().board) await readBoard(false);
  });
  $("open").onclick = () => $("file").click();
  $("file").onchange = run(openFile);
  $("save").onclick = () => download(current());
  $("undo").onclick = () => history(true);
  $("redo").onclick = () => history(false);
  $("validate").onclick = run(() => validate(current(), true));
  $("read").onclick = run(() => readBoard(true));
  $("deploy").onclick = run(() => mutate("deploy"));
  $("trial").onclick = run(startTrial);
  $("cancel").onclick = run(stopTrial);
  $("live-preview").onclick = run(togglePreview);
  document.addEventListener("visibilitychange", () => {
    if (document.hidden) stopPreview();
  });
  window.addEventListener("pagehide", stopPreview);
  $("preview").onclick = run(() => {
    if (!preview) return current().images ? view(current().images.original) : acquire(false);
  });
  $("capture").onclick = run(() => acquire(false));
  $("ab").onclick = run(() => acquire(true));
  $("close-viewer").onclick = () => $("viewer").close();
  $("viewer").onclick = e => {
    if (e.target === $("viewer")) $("viewer").close();
  };
  $("viewer").onclose = () => $("viewer").querySelector("img").removeAttribute("src");
  document.addEventListener("keydown", e => {
    if (
      !(e.ctrlKey || e.metaKey) ||
      e.key.toLowerCase() !== "z" ||
      e.target.matches("input,textarea") ||
      busy ||
      current().raw != null
    )
      return;
    e.preventDefault();
    history(!e.shiftKey);
  });
  new ResizeObserver(() => {
    drawPanel();
    metrics();
  }).observe($("editor"));
  window.addEventListener("beforeunload", e => {
    if (Object.values(sessions).some(s => s.raw != null || s.changes.length)) {
      e.preventDefault();
      e.returnValue = true;
    }
  });
}
async function start() {
  const session = await fetch("/session").then(r => r.json());
  token = session.token;
  const init = await api("init");
  target = init.target;
  factory = init.sensors;
  fields = init.fields;
  for (const [name, doc] of Object.entries(factory)) {
    const s = { sensor: name, version: 0, lamp: 0, bank: "base", lut: 0, filter: "", field: null };
    sessions[name] = s;
    loadDocument(s, doc, name + ".json", null);
    if (await validate(s, false)) s.factoryDigest = s.digest;
  }
  wire();
  render();
  $("editor").setAttribute("aria-busy", "false");
  connection(false);
  notice("已载入两份出厂 IQ，编辑与导出可离线使用");
  if (target === "offline") return;
  await refresh(true);
  setInterval(countdown, 250);
  setInterval(() => {
    if (!document.hidden && !busy && !pendingStatus && connected) refresh();
  }, 2000);
  if (connected)
    await operation("正在读取前后摄 IQ…", async () => {
      for (const s of Object.values(sessions)) {
        const value = await api("read", { sensor: s.sensor });
        s.board = value;
        if (s.raw == null && s.version === 1 && s.digest !== value.digest)
          loadDocument(s, value.document, s.sensor + ".json", value.digest);
      }
      render(true);
      notice("已同步前后摄配置 · " + target, "accent");
    });
}
run(start)();
