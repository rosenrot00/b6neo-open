const tickVoltage = new Intl.NumberFormat("en", {maximumFractionDigits: 3});
const chartColors = {grid: "#27383f", text: "#9aacb4", cursor: "#647d86", field: "#101a20"};

function tickStep(range) {
  const step = range / 4;
  const magnitude = 10 ** Math.floor(Math.log10(step));
  return [1, 2, 5, 10].find(size => size * magnitude >= step) * magnitude;
}

function timeTick(ms) {
  const seconds = Math.round(ms / 1000);
  if (seconds < 60) return `${seconds} s`;
  if (seconds < 3600) return `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, "0")}`;
  return `${Math.floor(seconds / 3600)}:${String(Math.floor(seconds / 60) % 60).padStart(2, "0")} h`;
}

function findNearest(points, time) {
  let low = 0;
  let high = points.length - 1;
  while (low < high) {
    const middle = Math.floor((low + high) / 2);
    if (points[middle].time < time) low = middle + 1;
    else high = middle;
  }
  return low > 0 && time - points[low - 1].time < points[low].time - time ? points[low - 1] : points[low];
}

export function createVoltageChart(canvas, inspect) {
  const ctx = canvas.getContext("2d");
  let points = [];
  let series = [];
  let start = 0;
  let pointer = null;
  let hasData = false;
  let bottom = -Infinity;
  let top = Infinity;
  let step = 1;
  let nextFrame = null;

  function draw() {
    const {width, height} = canvas.getBoundingClientRect();
    if (!width || !height) return;
    const dpi = window.devicePixelRatio || 1;
    const pixelWidth = Math.round(width * dpi);
    const pixelHeight = Math.round(height * dpi);
    if (canvas.width !== pixelWidth || canvas.height !== pixelHeight) {
      canvas.width = pixelWidth;
      canvas.height = pixelHeight;
    }
    ctx.setTransform(dpi, 0, 0, dpi, 0, 0);
    ctx.clearRect(0, 0, width, height);
    ctx.font = "11px system-ui, sans-serif";
    ctx.lineWidth = 1;
    const left = 64, right = width - 28, upper = 16, lower = height - 31;
    const span = Math.max(5000, (points.at(-1)?.time ?? start) - start);
    const xAt = time => left + (time - start) / span * (right - left);
    const yAt = value => lower - (value - bottom) / (top - bottom) * (lower - upper);

    function line(x1, y1, x2, y2) {
      ctx.beginPath();
      ctx.moveTo(x1, y1);
      ctx.lineTo(x2, y2);
      ctx.stroke();
    }

    ctx.strokeStyle = chartColors.grid;
    ctx.fillStyle = chartColors.text;
    ctx.textAlign = "right";
    ctx.textBaseline = "middle";
    const gridLines = hasData ? Math.round((top - bottom) / step) : 4;
    for (let index = 0; index <= gridLines; index++) {
      const tick = bottom + index * step;
      const y = lower - (lower - upper) * index / gridLines;
      line(left, y, right, y);
      if (hasData) ctx.fillText(`${tickVoltage.format(tick / 1000)} V`, left - 8, y);
    }
    const divisions = width < 420 ? 3 : 5;
    ctx.textAlign = "center";
    for (let index = 0; index <= divisions; index++) {
      const x = left + (right - left) * index / divisions;
      line(x, upper, x, lower);
      if (hasData) ctx.fillText(timeTick(span * index / divisions), x, lower + 17);
    }

    if (!hasData) {
      inspect(null);
      return;
    }

    ctx.save();
    ctx.beginPath();
    ctx.rect(left - 3, upper - 3, right - left + 6, lower - upper + 6);
    ctx.clip();
    ctx.lineWidth = 1.75;
    ctx.lineJoin = "round";
    for (const trace of series) {
      ctx.beginPath();
      ctx.strokeStyle = trace.color;
      let previous = null;
      for (const point of points) {
        const value = trace.value(point);
        if (value == null) {
          previous = null;
          continue;
        }
        const x = xAt(point.time), y = yAt(value);
        if (previous == null || point.gap || point.time - previous.time > 3000) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
        previous = point;
      }
      ctx.stroke();
    }

    const time = pointer == null ? null : start + (pointer - left) / (right - left) * span;
    const pointed = time == null ? null : findNearest(points, time);
    const sample = pointed ?? points.at(-1);
    if (pointed) {
      ctx.strokeStyle = chartColors.cursor;
      ctx.lineWidth = 1;
      ctx.setLineDash([3, 4]);
      const x = xAt(pointed.time);
      line(x, upper, x, lower);
      ctx.setLineDash([]);
    }
    for (const trace of series) {
      const value = trace.value(sample);
      if (value == null) continue;
      ctx.fillStyle = trace.color;
      ctx.beginPath();
      ctx.arc(xAt(sample.time), yAt(value), 3, 0, Math.PI * 2);
      ctx.fill();
      ctx.strokeStyle = chartColors.field;
      ctx.lineWidth = 1;
      ctx.stroke();
    }
    ctx.restore();
    inspect(pointed, timeTick(sample.time - start));
  }

  function requestDraw() {
    if (nextFrame != null) return;
    nextFrame = requestAnimationFrame(() => {
      nextFrame = null;
      draw();
    });
  }

  new ResizeObserver(requestDraw).observe(canvas);
  canvas.addEventListener("pointermove", event => {
    pointer = event.clientX - canvas.getBoundingClientRect().left;
    requestDraw();
  });
  canvas.addEventListener("pointerleave", () => {
    pointer = null;
    requestDraw();
  });

  return (samples, traces, startTime) => {
    points = samples;
    series = traces;
    start = startTime ?? points[0]?.time ?? 0;
    let min = Infinity;
    let max = -Infinity;
    for (const point of points) {
      for (const trace of series) {
        const value = trace.value(point);
        if (value == null) continue;
        min = Math.min(min, value);
        max = Math.max(max, value);
      }
    }
    hasData = min !== Infinity;
    if (hasData) {
      const pad = Math.max(10, (max - min) * 0.08);
      step = tickStep(max - min + 2 * pad);
      bottom = Math.max(0, Math.floor((min - pad) / step) * step);
      top = Math.ceil((max + pad) / step) * step;
    }
    draw();
    return hasData;
  };
}
