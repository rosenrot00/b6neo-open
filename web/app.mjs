import {
  HID_FILTER, HidTransport, commands, profiles, dcPower, balanceOnly, balancing, detectedCellCount,
  modeLabel, programFields, states, isActive, canStart, faultMessage,
  startProgram, readProgramOptions, identifyTelemetry, readTelemetry, readResistance, program, assertAck, batteryPercent,
} from "./protocol.mjs";
import {installFirmwareDialog} from "./firmware-dialog.mjs";
import {createVoltageChart} from "./voltage-chart.mjs";
import {voltageCsv, voltageSample, voltageSeries} from "./voltage-log.mjs";

const $ = id => document.getElementById(id);
const form = $("program-form");
const typeSelect = $("chemistry");
const cellSelect = $("series");
const modeSelect = $("mode");
let fields = [];
const tabs = [...document.querySelectorAll("[role=tab]")];
const cellTiles = Array.from({length: 6}, (_, index) => {
  const tile = document.createElement("div");
  tile.className = "cell";
  const name = document.createElement("span");
  name.className = "cell-name";
  name.textContent = "C" + (index + 1);
  const reading = document.createElement("strong");
  const value = document.createElement("span");
  const unit = document.createElement("span");
  unit.className = "cell-value-unit";
  unit.textContent = " V";
  reading.append(value, unit);
  const resistance = document.createElement("span");
  resistance.className = "cell-resistance";
  resistance.hidden = true;
  tile.append(name, reading, resistance);
  $("cell-values").append(tile);
  return {tile, value, unit, resistance};
});
const hid = isSecureContext ? navigator.hid : null;
const formatters = [0, 1, 2, 3].map(digits => new Intl.NumberFormat("en", {
  minimumFractionDigits: digits, maximumFractionDigits: digits, useGrouping: false,
}));
const number = (value, digits) => formatters[digits].format(value);
const volts = (mv, digits = 3) => mv ? number(mv / 1000, digits) : "—";
const mode = () => Number(typeSelect.value) === dcPower ? null : modeSelect.value;
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const pollInterval = 1000;
const liveWindow = 120000;
const emptySeries = {pack: "No battery voltage", cells: "No cell voltages", input: "No input voltage"};
const noDevice = "No B6neo selected.";

let session = null;
let connecting = false;
let lastReading = null;
let action = null;
let pollTimer;
let pollTask;
let liveSamples = [];
let recording = null;
let showRecording = false;
let gapBeforeNextSample = false;
let chartGroup = "pack";
let chartSamples = [];
let chartSeries = voltageSeries.pack;
let draftEdited = false;

function text(id, value) {
  const element = $(id);
  if (element.textContent !== value) element.textContent = value;
}

function clock(seconds) {
  const hours = Math.floor(seconds / 3600);
  const minutes = Math.floor(seconds / 60) % 60;
  const suffix = String(seconds % 60).padStart(2, "0");
  return hours ? hours + ":" + String(minutes).padStart(2, "0") + ":" + suffix : minutes + ":" + suffix;
}

function replaceOptions(select, values, label, selected) {
  select.replaceChildren(...values.map(value => new Option(label(value), value)));
  select.value = values.includes(selected) ? selected : values[0];
}

function updateSetup({cells = Number(cellSelect.value), selectedMode = mode(), values = {}} = {}) {
  const chemistry = Number(typeSelect.value);
  const profile = profiles[chemistry];
  const dc = chemistry === dcPower;
  $("series-setting").hidden = dc;
  $("mode-setting").hidden = dc;
  if (!dc) {
    replaceOptions(cellSelect, profile.cells, value => value + "S",
      profile.cells.includes(cells) ? cells : profile.defaultCells);
    replaceOptions(modeSelect, profile.modes, value => modeLabel(profile, value), selectedMode);
  }

  const template = $("number-setting").content.firstElementChild;
  $("number-settings").replaceChildren();
  fields = programFields(chemistry, mode()).map(field => {
    const row = template.cloneNode(true);
    const input = row.querySelector("input");
    const label = row.querySelector("label");
    const range = row.querySelector("[data-range]");
    const {id, unit, divisor, digits} = field;
    const {min, max, step, initial} = field.range;
    const desired = values[id];
    const value = desired >= min && desired <= max && (desired - min) % step === 0 ? desired : initial;
    Object.assign(input, {id, min: min / divisor, max: max / divisor, step: step / divisor,
      value: (value / divisor).toFixed(digits)});
    range.id = id + "-range";
    input.setAttribute("aria-describedby", range.id);
    label.htmlFor = id;
    row.querySelector("[data-label]").textContent = field.label;
    const steps = number(min / divisor, digits) + "–" + number(max / divisor, digits);
    range.textContent = unit ? steps + " " + unit : steps;
    row.querySelector("[data-unit]").textContent = unit;
    for (const button of row.querySelectorAll("[data-step]")) {
      button.setAttribute("aria-controls", id);
      button.setAttribute("aria-label", (button.dataset.step === "down" ? "Decrease " : "Increase ") + field.label.toLowerCase());
    }
    const reset = row.querySelector("[data-reset-for]");
    if (!dc && (id === "target" || id === "discharge-target")) {
      input.dataset.default = (initial / divisor).toFixed(digits);
      reset.dataset.resetFor = id;
      reset.setAttribute("aria-label", "Reset " + field.label.toLowerCase() + " to default");
    } else {
      reset.remove();
    }
    $("number-settings").append(row);
    return {...field, input};
  });
  renderControls();
}

function settingValue(field) {
  const value = field.input.valueAsNumber;
  if (!field.input.validity.valid || !Number.isFinite(value)) return "—";
  return number(value, field.digits) + (field.unit ? " " + field.unit : "");
}

function renderFacts(id, facts) {
  const list = $(id);
  const key = JSON.stringify(facts);
  if (list.dataset.values === key) return;
  list.dataset.values = key;
  list.replaceChildren(...facts.map(([label, value]) => {
    const row = document.createElement("div");
    const term = document.createElement("dt");
    const detail = document.createElement("dd");
    term.textContent = label;
    detail.textContent = value;
    row.append(term, detail);
    return row;
  }));
}

function balanceOnlySupported() {
  const current = session?.program;
  return Boolean(current?.balanceOnlySupported &&
    (Number(typeSelect.value) === 0 || current.balanceOnlyMultiChemistry));
}

function setupCellCount() {
  return mode() === balanceOnly ? detectedCellCount(lastReading?.cells) : Number(cellSelect.value);
}

function renderProgram(running) {
  const profile = profiles[Number(typeSelect.value)];
  const dc = Number(typeSelect.value) === dcPower;
  const autoCells = mode() === balanceOnly;
  const cells = setupCellCount();
  const name = !dc && cells ? profile.name + " " + cells + "S" : profile.name;
  cellSelect.hidden = autoCells;
  $("detected-series").hidden = !autoCells;
  text("detected-series-option", cells ? cells + "S (auto)" : "Auto");
  const facts = dc ? [] : [["Mode", modeLabel(profile, mode())]];
  facts.push(...fields.map(field => [field.label, settingValue(field)]));
  text("setup-name", name);
  renderFacts("setup-facts", facts);
  const needsUpdate = session && (dc && !session.programOptions ||
    mode() === balanceOnly && !balanceOnlySupported());
  const updateHint = dc ? "Update B6neo Open to run DC Power over USB."
    : "Update B6neo Open to run Balance Only.";
  const needMoreCells = autoCells && cells < 2;
  const cellsHint = "Connect a balance plug with 2–6 cells.";
  const cycleHint = session && !session.programOptions && fields.some(field => field.id === "cycle-rest");
  text("setup-hint", needsUpdate ? updateHint : needMoreCells ? cellsHint
    : cycleHint ? "This firmware uses the cycle settings saved on the B6neo."
    : running ? "Settings for the next run." : "Settings are sent to the B6neo when you press Start.");
  $("activity-setup-hint").hidden = (!needsUpdate && !needMoreCells) || running;
  text("activity-setup-hint", needsUpdate ? updateHint : cellsHint);
  text("activity-program-title", running ? "Running program" : "Selected program");
  const dcOutput = lastReading?.signedCurrent && lastReading.state === 10;
  const live = running && !dcOutput ? session?.program : null;
  const liveName = live ? profiles[live.chemistry].name + (live.cells ? " " + live.cells + "S" : "") : "";
  const liveSummary = dcOutput ? "DC Power" : live ? [liveName, live.label].filter(Boolean).join(" / ") : "";
  const activeName = dcOutput ? "DC Power" : liveName || "On the B6neo";
  const activeFacts = live?.label ? [["Mode", live.label]] : [];
  $("live-program").hidden = !liveSummary;
  text("live-program", liveSummary);
  text("activity-name", running ? activeName : name);
  renderFacts("activity-facts", running ? activeFacts : facts);
  $("edit-program").hidden = running;
}

function showView(view, focus = false) {
  for (const tab of tabs) {
    const selected = tab.id === "tab-" + view;
    tab.setAttribute("aria-selected", String(selected));
    tab.tabIndex = selected ? 0 : -1;
    $(tab.getAttribute("aria-controls")).hidden = !selected;
    if (selected && focus) tab.focus();
  }
  if (view === "activity") renderChart();
}

function feedback(message, error = false) {
  text("feedback", message);
  $("feedback").hidden = !message;
  $("feedback").dataset.kind = error ? "error" : "";
}

function notice(message) {
  text("connection-note", message);
  $("connection-note").hidden = !message;
}

function irFeedback(message, error = false) {
  const label = $("ir-feedback");
  text("ir-feedback", message);
  label.hidden = !message;
  label.dataset.kind = error ? "error" : "";
}

function renderControls() {
  const state = lastReading?.state;
  const connected = Boolean(session) && !connecting;
  const readOnly = connected && !session.extended;
  const measuring = action === commands.resistance || lastReading?.ir?.measuring;
  const control = connected && session.extended && !action && !measuring;
  const dc = Number(typeSelect.value) === dcPower;
  const hasProgramOptions = Boolean(session?.programOptions);
  const balanceReady = mode() !== balanceOnly ||
    (balanceOnlySupported() && setupCellCount() >= 2);
  const ready = control && lastReading?.signedCurrent && canStart(state) &&
    (!dc || hasProgramOptions) && balanceReady;
  $("connection").dataset.kind = connected && lastReading ? "live" : "";
  text("connection-label", connecting ? "Connecting…" : !connected ? "Disconnected" :
    lastReading ? "Connected" : "No readings");
  $("connect").disabled = connecting || (!hid && !session);
  $("connect").classList.toggle("primary", !connected);
  $("connect").classList.toggle("secondary", connected);
  text("connect", connected ? "Disconnect USB" : "Connect USB");
  const running = session?.wasRunning || action === commands.stop;
  $("program-actions").hidden = readOnly;
  $("program-settings").disabled = running || connecting || measuring || (action === commands.start || action === commands.programOptions);
  $("start").hidden = running;
  $("stop").hidden = !running;
  $("stop").disabled = !control;
  $("tab-activity").dataset.running = String(running);
  text("start", dc ? "Start DC output" : "Start");
  for (const {id, input} of fields) input.disabled = connected && !hasProgramOptions &&
    (id === "cycle-count" || id === "cycle-rest");
  $("start").disabled = !ready || !fields.every(({input}) => input.disabled || input.value !== "" && input.validity.valid);
  for (const button of form.querySelectorAll("[data-step]")) {
    const input = $(button.getAttribute("aria-controls"));
    const value = input.valueAsNumber;
    button.disabled = input.disabled || (button.dataset.step === "down" ? value <= Number(input.min) : value >= Number(input.max));
  }
  for (const button of form.querySelectorAll("[data-reset-for]")) {
    const input = $(button.dataset.resetFor);
    button.hidden = input.matches(":disabled") || input.valueAsNumber === Number(input.dataset.default);
  }
  renderProgram(running);
  $("record").disabled = !recording?.active && (!connected || !lastReading);
  $("record").setAttribute("aria-pressed", String(Boolean(recording?.active)));
  text("record-label", recording?.active ? "Stop recording" : "Record");
  $("save-csv").disabled = !recording?.samples.length;
  $("measure-ir").disabled = !control || !lastReading?.ir?.ready;
  text("measure-ir", measuring ? "Measuring IR…" : "Measure IR");
  const irHint = connected && !session.resistanceSupported ? "Update B6neo Open to measure IR over USB."
    : connected && !running && !measuring && !lastReading?.ir?.ready
      ? "Check the battery and balance leads and the cell count on the B6neo." : "";
  text("ir-hint", irHint);
  $("ir-hint").hidden = !irHint;
  renderFirmwareDialog();
}

function renderTelemetry() {
  const reading = lastReading;
  const state = reading?.state;
  const flow = reading?.signedCurrent && state !== 10 && state !== balancing ? Math.sign(reading.current) : 0;
  const status = state === 10 && reading?.signedCurrent ? "DC output on" : states[state];
  $("activity-bar").dataset.kind = state === 2 ? "charge" : state === 3 ? "discharge" :
    state === 8 || state === 9 ? "error" : canStart(state) ? "ready" : "";
  text("operation-label", reading ? status ?? "Unknown status" : session ? "No readings" : "Disconnected");
  const dc = reading?.signedCurrent && state === 10 || session?.programOptions?.dcSelected;
  text("output-voltage-label", dc ? "Output voltage" : "Battery voltage");
  text("output-current-label", dc ? "Output current" : "Battery current");
  $("capacity-row").hidden = Boolean(dc) || state === balancing || session?.program?.mode === balanceOnly;
  $("output-side").classList.toggle("dc-output", Boolean(dc));
  const percent = dc ? null : batteryPercent(reading, session?.program);
  const level = percent == null ? "--%" : percent + "%";
  text("battery-level", level);
  $("battery-level").setAttribute("aria-label", percent == null ? "Battery level unavailable" : "Estimated battery level " + level);
  text("input", volts(reading?.input, 2));
  text("pack", volts(reading?.output));
  text("current", reading ? number(Math.abs(reading.current) / 1000, 2) : "—");
  $("flow-label").hidden = !flow;
  if (flow) $("output-side").dataset.flow = flow > 0 ? "charge" : "discharge";
  else delete $("output-side").dataset.flow;
  text("flow-label", flow > 0 ? "→ Into battery" : "← Out of battery");
  const cells = reading?.cells ?? [];
  const valid = cells.filter(Boolean);
  const minimum = Math.min(...valid);
  const maximum = Math.max(...valid);
  const comparable = valid.length >= 2;
  cellTiles.forEach(({tile, value, unit, resistance}, index) => {
    const mv = cells[index];
    tile.toggleAttribute("data-live", Boolean(mv));
    tile.dataset.extreme = comparable && minimum < maximum ? mv === minimum ? "low" : mv === maximum ? "high" : "" : "";
    value.textContent = volts(mv);
    unit.hidden = !mv;
    const mohms = reading?.ir?.cells[index];
    resistance.hidden = !mv || mohms == null;
    resistance.textContent = mohms == null ? "" : number(mohms, 0) + " mΩ";
  });
  text("cell-count", reading ? valid.length + " of 6 detected" : "—");
  text("delta", comparable ? (maximum - minimum) + " mV" : "—");
  text("cell-low", comparable ? "C" + (cells.indexOf(minimum) + 1) + " " + volts(minimum) + " V" : "—");
  text("cell-high", comparable ? "C" + (cells.indexOf(maximum) + 1) + " " + volts(maximum) + " V" : "—");
  text("capacity", reading?.capacity == null || (state === 0 && !reading.capacity) ? "—" : number(reading.capacity, 0) + " mAh");
  text("elapsed", reading?.seconds == null || (state === 0 && !reading.seconds) ? "—" : clock(reading.seconds));
  text("temperature", reading?.temperature == null ? "—" : number(reading.temperature, 0) + " °C");
  text("resistance", reading?.resistance == null ? "—" : number(reading.resistance, 0) + " mΩ");
  renderControls();
}

const drawChart = createVoltageChart($("voltage-chart"), (point, timeLabel) => {
  const sample = point ?? chartSamples.at(-1);
  $("chart-legend").replaceChildren(...chartSeries.map(series => {
    const item = document.createElement("span");
    const swatch = document.createElement("span");
    swatch.className = "trace-swatch";
    swatch.style.backgroundColor = series.color;
    swatch.setAttribute("aria-hidden", "true");
    const mv = sample ? series.value(sample) : null;
    item.append(swatch, mv ? series.name + " " + volts(mv) + " V" : series.name);
    return item;
  }));
  $("chart-time").hidden = !point;
  if (point) text("chart-time", timeLabel);
});

function renderChart() {
  const stored = showRecording && recording;
  chartSamples = stored ? recording.samples : liveSamples;
  const group = voltageSeries[chartGroup];
  const available = group.filter(series => chartSamples.some(sample => series.value(sample) != null));
  chartSeries = chartGroup === "cells" ? available : group;
  const hasData = drawChart(chartSamples, chartSeries, stored ? recording.startTime : undefined);
  $("chart-empty").hidden = hasData;
  text("chart-empty", !session && !chartSamples.length ? "Connect over USB to view voltage history." :
    !chartSamples.length && !lastReading ? "Waiting for the next reading…" :
    emptySeries[chartGroup] + " in the selected time range.");
  for (const key of Object.keys(voltageSeries)) $("show-" + key).setAttribute("aria-pressed", String(chartGroup === key));
  $("chart-source").hidden = !recording?.samples.length || recording.active;
  text("chart-source", stored ? "Show live" : "Show recording");
  $("capture-status").hidden = !recording && !chartSamples.length;
  $("capture-status").dataset.recording = String(Boolean(recording?.active));
  const elapsed = recording ? ((recording.samples.at(-1)?.time ?? recording.startTime) - recording.startTime) / 1000 : 0;
  const duration = clock(Math.floor(elapsed));
  const count = recording?.samples.length ?? 0;
  text("capture-status", recording?.active
    ? "Recording, " + count + " samples, " + duration
    : stored ? "Saved recording, " + count + " samples, " + duration
      : session ? "Live, last 2 minutes" : "Last live readings");
  renderControls();
}

function receive(reading) {
  const previousFault = lastReading?.fault;
  lastReading = reading;
  session.wasRunning = isActive(reading.state);
  const sample = voltageSample(reading);
  if (sample) {
    if (gapBeforeNextSample) sample.gap = true;
    liveSamples.push(sample);
    while (liveSamples[0].time < sample.time - liveWindow) liveSamples.shift();
    if (recording?.active) recording.samples.push(sample);
  }
  gapBeforeNextSample = !sample;
  notice("");
  if (reading.fault) feedback(session.extended ? faultMessage(reading.fault) : "Device fault F" + reading.fault, true);
  else if (previousFault) feedback("");
  renderTelemetry();
  renderChart();
}

async function refresh(active) {
  const reading = await readTelemetry(active.transport, active.extended);
  if (session !== active) return;
  if (active.extended && !(reading.signedCurrent && reading.state === 10)) {
    active.program = await readProgram(active);
  }
  if (session === active && active.resistanceSupported)
    reading.ir = await readResistance(active.transport).catch(() => null);
  if (session === active && active.programOptions)
    active.programOptions = await readProgramOptions(active.transport).catch(() => active.programOptions);
  if (session === active) receive(reading);
}

async function readProgram(active) {
  try {
    return program(await active.transport.request(commands.program, [1], 400));
  } catch {
    return null;
  }
}

function schedulePoll(active, delay = pollInterval) {
  if (session !== active || action) return;
  clearTimeout(pollTimer);
  pollTimer = setTimeout(async () => {
    if (session !== active || action) return;
    const task = refresh(active);
    pollTask = task;
    try {
      await task;
    } catch (error) {
      if (session !== active) return;
      gapBeforeNextSample = true;
      lastReading = null;
      notice("Readings interrupted. " + error.message);
      renderTelemetry();
    } finally {
      if (pollTask === task) pollTask = null;
      schedulePoll(active);
    }
  }, delay);
}

async function disconnect(message) {
  const previous = session;
  const possiblyRunning = previous?.wasRunning || (action === commands.start || action === commands.programOptions) || (previous?.extended && !lastReading);
  session = null;
  action = null;
  clearTimeout(pollTimer);
  lastReading = null;
  if (recording?.active) recording.active = false;
  $("device-version").hidden = true;
  notice("");
  irFeedback("");
  feedback(possiblyRunning ? "USB disconnected. Check the B6neo for a running program." : message);
  renderTelemetry();
  renderChart();
  try { await previous?.transport.close(); }
  catch { /* The device might already have been unplugged. */ }
}

async function attach(device) {
  const active = {device, transport: new HidTransport(device), extended: false};
  session = active;
  try {
    await active.transport.open();
    const {version, extended, reading} = await identifyTelemetry(active.transport);
    if (session !== active) return;
    active.extended = extended;
    liveSamples = [];
    gapBeforeNextSample = false;
    const initial = voltageSample(reading);
    if (!showRecording && initial && !voltageSeries[chartGroup].some(series => series.value(initial) != null)) {
      chartGroup = initial.pack ? "pack" : initial.cells.some(Boolean) ? "cells" : "input";
    }
    text("device-version", "USB V" + version);
    $("device-version").hidden = false;
    const selected = extended ? await readProgram(active) : null;
    if (session !== active) return;
    const ir = extended ? await readResistance(active.transport).catch(() => null) : null;
    if (session !== active) return;
    active.resistanceSupported = Boolean(ir);
    reading.ir = ir;
    active.program = selected;
    const options = extended ? await readProgramOptions(active.transport).catch(() => null) : null;
    if (session !== active) return;
    active.programOptions = options;
    if (!draftEdited && options?.dcSelected) {
      typeSelect.value = dcPower;
      updateSetup({values: {target: options.dcVoltage, "current-setpoint": options.dcCurrent}});
    } else if (!draftEdited && selected &&
      (selected.mode === balanceOnly || profiles[selected.chemistry].cells.includes(selected.cells))) {
      typeSelect.value = selected.chemistry;
      updateSetup({cells: selected.cells, selectedMode: selected.mode, values: {
        "current-setpoint": selected.mode === "discharge" ? selected.dischargeCurrent : selected.chargeCurrent,
        "discharge-current": selected.dischargeCurrent,
        "cycle-count": options?.cycleCount, "cycle-rest": options?.cycleRest,
      }});
    }
    feedback(extended ? "" : "Readings available. Start programs on the B6neo.");
    receive(reading);
    schedulePoll(active);
  } catch (error) {
    if (session === active) {
      await disconnect("");
      notice(error.message);
    }
  }
}

async function run(command, body) {
  const active = session;
  const starting = command !== commands.stop;
  if (!active?.extended || action ||
      (starting && (!lastReading?.signedCurrent || !canStart(lastReading.state)))) return;
  action = command;
  clearTimeout(pollTimer);
  feedback(starting ? "Requesting start…" : "Requesting stop…");
  renderControls();
  try {
    await pollTask?.catch(() => {});
    if (session !== active) return;
    if (starting && (!lastReading?.signedCurrent || !canStart(lastReading.state))) {
      feedback("The B6neo state has changed. Check the device and try again.", true);
      return;
    }
    assertAck(await active.transport.request(command, body), command);
    for (let attempt = 0; attempt < 4; attempt++) {
      await refresh(active);
      if (session !== active || lastReading.fault) return;
      const state = lastReading.state;
      if (starting ? [2, 3, 6, 10, balancing].includes(state) : canStart(state)) {
        feedback("");
        return;
      }
      await sleep(200);
      if (session !== active) return;
    }
    feedback(starting ? "Start sent. Waiting for device status." : "Stop sent. Waiting for confirmation.", !starting);
  } catch (error) {
    if (session === active) feedback((starting ? "Start" : "Stop") + " not confirmed. " + error.message, true);
  } finally {
    if (session === active) {
      action = null;
      renderControls();
      schedulePoll(active, 0);
    }
  }
}

async function measureResistance() {
  const active = session;
  if (!active?.resistanceSupported || action || !lastReading?.ir?.ready) return;
  action = commands.resistance;
  clearTimeout(pollTimer);
  irFeedback("Requesting IR measurement…");
  renderControls();
  try {
    await pollTask?.catch(() => {});
    if (session !== active) return;
    const reply = await readResistance(active.transport, true);
    if (!reply.accepted) throw new Error("The B6neo is not ready to measure IR.");
    irFeedback("The B6neo is measuring internal resistance.");
    const deadline = performance.now() + 8000;
    while (session === active && performance.now() < deadline) {
      const result = await readResistance(active.transport).catch(() => null);
      if (session !== active) return;
      if (result && result.sequence !== reply.sequence && !result.measuring) {
        if (lastReading) lastReading.ir = result;
        if (result.outcome === "done") irFeedback("IR measurement complete.");
        else if (result.outcome === "aborted") irFeedback("IR measurement cancelled.");
        else irFeedback(faultMessage(result.fault) || "IR measurement failed.", true);
        renderTelemetry();
        return;
      }
      await sleep(200);
    }
    if (session === active) throw new Error("The B6neo has not reported an IR result.");
  } catch (error) {
    if (session === active) irFeedback(error.message, true);
  } finally {
    if (session === active) {
      action = null;
      renderControls();
      schedulePoll(active, 0);
    }
  }
}

function idleForWizard(reading) {
  return Boolean(reading?.signedCurrent && canStart(reading.state) &&
    !reading.fault && reading.current === 0 && !reading.ir?.measuring);
}

async function enterWizard() {
  const active = session;
  if (!active?.extended || action || !idleForWizard(lastReading))
    throw new Error("Open the Updating Wizard while the B6neo is idle.");
  if (active.programOptions?.dcSelected) throw new Error("Exit DC Power on the B6neo before opening the Updating Wizard.");

  action = commands.wizard;
  clearTimeout(pollTimer);
  renderControls();
  try {
    await pollTask?.catch(() => {});
    if (session !== active) throw new Error("USB disconnected.");
    const reading = await readTelemetry(active.transport, true);
    if (session !== active) throw new Error("USB disconnected.");
    if (active.resistanceSupported) reading.ir = await readResistance(active.transport);
    if (session !== active || !idleForWizard(reading))
      throw new Error("The B6neo is not idle.");

    try {
      await active.transport.send(commands.wizard, []);
    } catch (error) {
      if (session === active) throw error;
    }
    if (session === active) await disconnect("");
  } finally {
    if (session === active) {
      action = null;
      renderControls();
      schedulePoll(active, 0);
    }
  }
}

function toggleRecording() {
  if (recording?.active) recording.active = false;
  else {
    if (!session || !lastReading) return;
    if (recording && recording.samples.length > recording.exported &&
        !window.confirm("Start a new recording before saving the previous one to CSV?")) return;
    recording = {active: true, startTime: performance.now(), startedAt: new Date(), samples: [], exported: 0};
    showRecording = true;
  }
  renderChart();
}

function saveRecording() {
  if (!recording?.samples.length) return;
  const csv = voltageCsv(recording.samples, recording.startTime);
  const url = URL.createObjectURL(new Blob([csv], {type: "text/csv;charset=utf-8"}));
  const link = document.createElement("a");
  const date = recording.startedAt.toISOString().slice(0, 19).replaceAll(":", "-");
  link.download = "b6neo-voltage-" + date + "Z.csv";
  link.href = url;
  document.body.append(link);
  link.click();
  link.remove();
  recording.exported = recording.samples.length;
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

$("connect").addEventListener("click", async () => {
  if (session) return disconnect("");
  if (!hid || connecting) return;
  connecting = true;
  notice("");
  renderControls();
  try {
    const [device] = await hid.requestDevice({filters: [HID_FILTER]});
    if (device) await attach(device);
    else notice(noDevice);
  } catch (error) {
    notice(error.name === "NotFoundError" ? noDevice : "USB selection failed. " + error.message);
  } finally {
    connecting = false;
    renderControls();
  }
});
hid?.addEventListener("disconnect", event => {
  if (session?.device === event.device) void disconnect("USB connection lost.");
});

for (const key of Object.keys(voltageSeries)) {
  $("show-" + key).addEventListener("click", () => { chartGroup = key; renderChart(); });
}
$("chart-source").addEventListener("click", () => { showRecording = !showRecording; renderChart(); });
$("record").addEventListener("click", toggleRecording);
$("save-csv").addEventListener("click", saveRecording);

tabs.forEach((tab, index) => {
  tab.addEventListener("click", () => showView(tab.id.slice(4)));
  tab.addEventListener("keydown", event => {
    const targets = {ArrowLeft: (index - 1 + tabs.length) % tabs.length,
      ArrowRight: (index + 1) % tabs.length, Home: 0, End: tabs.length - 1};
    if (!Object.hasOwn(targets, event.key)) return;
    event.preventDefault();
    showView(tabs[targets[event.key]].id.slice(4), true);
  });
});
document.querySelectorAll("[data-view]").forEach(button => {
  button.addEventListener("click", () => showView(button.dataset.view, true));
});
$("cell-history").addEventListener("click", () => {
  chartGroup = "cells";
  showView("activity", true);
  $("chart-title").scrollIntoView({block: "nearest"});
});

form.addEventListener("change", event => {
  draftEdited = true;
  if (event.target === typeSelect) updateSetup({cells: 0, selectedMode: null});
  else if (event.target === modeSelect) updateSetup();
  else renderControls();
});
form.addEventListener("input", event => {
  if (event.target.type !== "number") return;
  draftEdited = true;
  renderControls();
});
form.addEventListener("click", event => {
  const button = event.target.closest("button");
  if (!button) return;
  if (button.dataset.step) {
    const input = $(button.getAttribute("aria-controls"));
    if (button.dataset.step === "down") input.stepDown();
    else input.stepUp();
    draftEdited = true;
    renderControls();
  } else if (button.dataset.resetFor) {
    const input = $(button.dataset.resetFor);
    input.value = input.dataset.default;
    draftEdited = true;
    renderControls();
    input.focus();
  }
});
form.addEventListener("submit", event => {
  event.preventDefault();
  if ($("start").disabled || $("view-activity").hidden) return;
  try {
    const values = Object.fromEntries(fields.map(field => [field.id, field.input.disabled ? field.range.initial : Math.round(field.input.valueAsNumber * field.divisor)]));
    const {command, body} = startProgram({chemistry: Number(typeSelect.value), cells: setupCellCount(),
      mode: mode(), values, programOptions: session?.programOptions,
      balanceOnlySupported: balanceOnlySupported()});
    void run(command, body);
  } catch (error) {
    feedback(error.message, true);
  }
});
$("stop").addEventListener("click", () => { void run(commands.stop, [1]); });
$("measure-ir").addEventListener("click", () => { void measureResistance(); });

const renderFirmwareDialog = installFirmwareDialog(hid, () => ({
  connected: Boolean(session),
  connecting,
  running: Boolean(session?.wasRunning),
  idle: Boolean(session?.extended && !action && !connecting && idleForWizard(lastReading)),
}), enterWizard);

replaceOptions(typeSelect, profiles.map((_, index) => index), index => profiles[index].name, 1);
updateSetup({cells: 4});
feedback("");
renderTelemetry();
renderChart();
if (!hid) notice("WebHID is unavailable. Open this page over localhost or HTTPS in desktop Chrome or Edge.");
