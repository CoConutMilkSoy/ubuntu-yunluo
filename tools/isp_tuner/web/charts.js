// SPDX-License-Identifier: GPL-3.0-only
const colors = ["#67e2c4", "#8bb5ff", "#ffc77e", "#f88c96"];

function surface(canvas) {
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  const ratio = Math.min(window.devicePixelRatio || 1, 3);
  canvas.width = Math.round(width * ratio);
  canvas.height = Math.round(height * ratio);
  const ctx = canvas.getContext("2d");
  ctx.scale(ratio, ratio);
  ctx.lineWidth = 1;
  ctx.font = '11px "DejaVu Sans Mono", monospace';
  ctx.fillStyle = "#98a4b6";
  ctx.strokeStyle = "#303741";
  return { ctx, width, height };
}

export function chart(canvas, lines, { yMax, xLabels, marker, dots = false, xCount } = {}) {
  if (!canvas || !canvas.clientWidth) return;
  const { ctx, width, height } = surface(canvas);
  const left = 46,
    bottom = height - 25;
  const area = width - left - 16;
  const n = xCount || lines[0].values.length;
  const x = i => left + (i * area) / Math.max(1, n - 1);
  const y = v => bottom - ((bottom - 10) * v) / yMax;
  ctx.beginPath();
  ctx.textAlign = "right";
  ctx.textBaseline = "middle";
  for (let i = 0; i <= 4; i++) {
    const value = (i / 4) * yMax;
    ctx.fillText(Math.round(value).toString(), left - 9, y(value));
    ctx.moveTo(left, Math.round(y(value)) + 0.5);
    ctx.lineTo(width - 15, Math.round(y(value)) + 0.5);
  }
  ctx.stroke();
  ctx.textAlign = "center";
  const ticks = Math.max(1, Math.min(n - 1, Math.floor(area / 58)));
  for (let i = 0; i <= ticks; i++) {
    const j = Math.round(((n - 1) * i) / ticks);
    ctx.fillText(String(xLabels ? xLabels[j] : j), x(j), bottom + 16);
  }
  for (const [index, line] of lines.entries()) {
    const values = line.values;
    const color = line.color || colors[index % colors.length];
    ctx.lineJoin = "round";
    ctx.lineCap = "round";
    ctx.strokeStyle = color;
    ctx.lineWidth = line.reference ? 1.3 : 2.15;
    ctx.setLineDash(line.reference ? [4, 5] : []);
    ctx.beginPath();
    values.forEach((v, i) => {
      const pos = (i * (n - 1)) / Math.max(values.length - 1, 1);
      if (!i) ctx.moveTo(x(pos), y(v));
      else ctx.lineTo(x(pos), y(v));
    });
    ctx.stroke();
    if (line.fill) {
      ctx.lineTo(x(n - 1), bottom);
      ctx.lineTo(x(0), bottom);
      ctx.closePath();
      const grad = ctx.createLinearGradient(0, 0, 0, bottom);
      grad.addColorStop(0, color + "30");
      grad.addColorStop(1, color + "04");
      ctx.fillStyle = grad;
      ctx.fill();
    }
    if (dots && !line.reference) {
      ctx.fillStyle = color;
      values.forEach((v, i) => {
        ctx.beginPath();
        ctx.arc(x(i), y(v), 3.2, 0, Math.PI * 2);
        ctx.fill();
      });
    }
  }
  if (marker != null && marker >= 0 && marker < n) {
    ctx.setLineDash([3, 4]);
    ctx.strokeStyle = "#d4d9e4";
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    ctx.moveTo(x(marker), 10);
    ctx.lineTo(x(marker), bottom);
    ctx.stroke();
  }
  return { left, span: area, bottom, yMax, n };
}

export function histogram(canvas, counts) {
  if (!canvas.clientWidth) return;
  const { ctx, width, height } = surface(canvas);
  const base = height - 22;
  const total = counts?.reduce((a, b) => a + b, 0) || 0;
  const step = width / 16;
  ctx.textBaseline = "bottom";
  for (let i = 0; i < 16; ++i) {
    ctx.fillStyle = "#252b33";
    ctx.fillRect(i * step + 1, 1, step - 3, base);
    if (total) {
      const size = Math.max(counts[i] ? 1 : 0, (counts[i] / Math.max(...counts)) * base);
      ctx.fillStyle = i === 15 ? "#ffc77e" : "#67d8bd";
      ctx.fillRect(i * step + 1, 1 + base - size, step - 3, size);
    }
  }
  ctx.fillStyle = "#99a5b6";
  for (const [value, align] of [
    [0, "left"],
    [64, "center"],
    [128, "center"],
    [192, "center"],
    [255, "right"],
  ]) {
    ctx.textAlign = align;
    ctx.fillText(String(value), (value / 255) * width, height);
  }
}
