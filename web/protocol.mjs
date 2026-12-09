export const HID_FILTER = {vendorId: 0, productId: 1, usagePage: 0xff00, usage: 1};
const runtimeModel = "B6OPEN";
const legacyModel = "100198";

export const commands = Object.freeze({identity: 0x57, snapshot: 0x70, status: 0x55, program: 0x5f, wizard: 0x60, resistance: 0x79, programOptions: 0x7a, start: 0x05, stop: 0xfe});

const ranges = (min, max, step, initial) => ({min, max, step, initial});
export const balanceOnly = "balanceOnly";
const lithiumModes = ["balance", "charge", balanceOnly, "storage", "discharge"];
const lithiumCodes = ["balance", "charge", "discharge", "storage", null, null, balanceOnly];
const lithium = (name, charge, storage, discharge) => ({
  name, cells: [1, 2, 3, 4, 5, 6], defaultCells: 4, charge, storage, discharge,
  modes: lithiumModes, codes: lithiumCodes, minCharge: 100,
});
const nickel = name => ({
  name, cells: Array.from({length: 15}, (_, index) => index + 1), defaultCells: 6,
  charge: ranges(-12, -3, 1, -6), discharge: ranges(600, 1000, 100, 900),
  modes: ["charge", "discharge", "repeak", "cycleCD", "cycleDC"],
  codes: ["charge", null, "discharge", "repeak", "cycleCD", "cycleDC"], minCharge: 200, deltaPeak: true,
});

export const dcPower = 8;
const dcVoltage = ranges(5000, 27000, 100, 5000);
const dcCurrent = ranges(1000, 10000, 100, 1000);
const cycleCount = ranges(1, 5, 1, 1);
const cycleRest = ranges(10, 120, 1, 10);

// Wire IDs and factory defaults match the firmware's saved profiles.
export const profiles = [
  lithium("LiPo", ranges(4150, 4250, 10, 4200), ranges(3750, 3900, 10, 3850), ranges(3000, 3400, 100, 3300)),
  lithium("LiIon", ranges(4050, 4250, 10, 4100), ranges(3700, 3850, 10, 3800), ranges(2900, 3300, 100, 3200)),
  lithium("LiFe", ranges(3580, 3700, 10, 3650), ranges(3250, 3400, 10, 3300), ranges(2600, 3000, 100, 2900)),
  lithium("LiHV", ranges(4250, 4500, 10, 4350), ranges(3850, 3950, 10, 3900), ranges(3100, 3500, 100, 3400)),
  nickel("NiMH"),
  nickel("NiCd"),
  {name: "Pb", cells: [3, 6], defaultCells: 6, charge: ranges(2300, 2750, 10, 2400),
    discharge: ranges(1800, 2000, 100, 1900), modes: ["charge", "agm", "cold", "discharge"],
    codes: ["charge", "discharge", null, null, "agm", "cold"], minCharge: 200},
  lithium("NaIon", ranges(3200, 3950, 10, 3450), ranges(3000, 3300, 10, 3200), ranges(1500, 3000, 100, 2700)),
  {name: "DC Power", cells: [], modes: []},
];

// Per-cell display voltage limits in firmware chemistry order, in mV.
const batteryLevelLimits = [
  [3000, 4200], [2900, 4200], [2600, 3600], [3100, 4350],
  [1000, 1450], [1000, 1450], [1800, 2400],
];

export function batteryPercent(reading, selectedProgram) {
  const chemistry = selectedProgram?.chemistry;
  const count = selectedProgram?.cells;
  const limits = batteryLevelLimits[chemistry];
  if (!limits || !profiles[chemistry].cells.includes(count) || !(reading?.output > 0)) return null;
  const taps = reading.cells?.slice(0, count) ?? [];
  const pack = taps.length === count && taps.every(mv => mv > 0)
    ? taps.reduce((sum, mv) => sum + mv, 0) : reading.output;
  const cellMv = Math.floor(pack / count);
  const [low, high] = limits;
  const percent = Math.floor((cellMv - low) * 100 / (high - low));
  return Math.max(0, Math.min(100, Math.round(percent / 5) * 5));
}

const modeLabels = {
  [balanceOnly]: "Balance Only",
  charge: "Charge", balance: "Balance Charge", storage: "Storage", discharge: "Discharge", repeak: "Re-Peak",
  cycleCD: "Cycle C → D", cycleDC: "Cycle D → C", agm: "AGM", cold: "Cold",
};
export const modeLabel = (profile, mode) => profile.name === "Pb" && mode === "charge" ? "Normal" : modeLabels[mode];

export function programFields(chemistry, mode) {
  if (mode === balanceOnly) return [];
  const field = (id, label, range, unit, divisor, digits) => ({id, label, range, unit, divisor, digits});
  if (chemistry === dcPower) return [
    field("target", "Output voltage", dcVoltage, "V", 1000, 1),
    field("current-setpoint", "Current limit", dcCurrent, "A", 1000, 1),
  ];
  const profile = profiles[chemistry];
  const discharge = mode === "discharge";
  const cycle = mode === "cycleCD" || mode === "cycleDC";
  const storage = mode === "storage";
  const delta = profile.deltaPeak && !discharge;
  const target = discharge ? profile.discharge : storage ? profile.storage : profile.charge;
  const dischargeCurrent = ranges(100, 2000, 100, profile.name === "NaIon" ? 100 : 2000);
  const chargeCurrent = ranges(profile.minCharge, 10000, 100, profile.name === "NaIon" ? 100 : 3000);
  const fields = [
    field("target", delta ? "Delta peak" : discharge ? "Cutoff voltage" : "Target voltage",
      target, delta ? "mV" : "V/cell", delta ? 1 : 1000, delta ? 0 : 2),
    field("current-setpoint", discharge ? "Discharge current" : "Charge current",
      discharge ? dischargeCurrent : chargeCurrent, "A", 1000, 1),
  ];
  if (storage || cycle)
    fields.push(field("discharge-current", "Discharge current", dischargeCurrent, "A", 1000, 1));
  if (cycle) {
    fields.push(field("discharge-target", "Cutoff voltage", profile.discharge, "V/cell", 1000, 2));
    fields.push(field("cycle-count", "Cycle count", cycleCount, "", 1, 0));
  }
  if (cycle || mode === "repeak")
    fields.push(field("cycle-rest", "Cycle rest", cycleRest, "min", 1, 0));
  return fields;
}

const running = 10;
const workStates = {1: running, 2: 0, 3: 6, 4: 9};
export const balancing = 11;
export const states = ["Ready", "Starting", "Charging", "Discharging", "Stopping", "Resting", "Complete", "Stopped", "Start rejected", "Fault", "Program running", "Balancing"];
export const isActive = state => state === running || state === balancing || (state >= 1 && state <= 5);
export const canStart = state => [0, 6, 7].includes(state);
const faultNames = {
  1: "Input voltage too low", 2: "Input voltage too high", 3: "Battery disconnected",
  4: "Invalid cell voltage", 5: "Invalid battery settings", 6: "Capacity limit reached",
  7: "Time limit reached", 8: "Charger too hot", 10: "Current or power limit exceeded",
  11: "Reverse polarity", 12: "Battery full", 13: "Input power lost", 14: "Output voltage too low",
  15: "Output overloaded", 16: "Check the balance connection", 17: "DC output active", 18: "Cell voltage spread too large",
  19: "Supply voltage too low", 20: "Invalid input power", 21: "No current detected", 22: "Offline",
  23: "Input voltage below cutoff", 24: "Input voltage above maximum", 30: "Supply voltage changed",
  31: "Measurement error", 32: "Power stage fault", 33: "IR measurement failed",
  34: "Wrong current direction", 35: "Controller restarted", 36: "Program not ready", 37: "Unsupported setting",
};

export function faultMessage(code) {
  return code ? `${faultNames[code] ?? "Unknown device fault"} (F${code})` : "";
}

function inRange(value, range) {
  return Number.isInteger(value) && value >= range.min && value <= range.max && (value - range.min) % range.step === 0;
}

export function detectedCellCount(cells) {
  if (!cells?.length || cells.length > 6) return 0;
  const gap = cells.findIndex(mv => !mv);
  return gap < 0 ? cells.length : cells.slice(gap).some(Boolean) ? 0 : gap;
}

export function startProgram({chemistry, cells, mode, values, programOptions, balanceOnlySupported}) {
  const profile = profiles[chemistry];
  const dc = chemistry === dcPower;
  if (!profile || (!dc && (!profile.cells.includes(cells) || !profile.modes.includes(mode))))
    throw new Error("Check the battery type, cell count and mode.");
  if (mode === balanceOnly) {
    if (cells < 2) throw new Error("Balance Only requires at least two cells.");
    if (!balanceOnlySupported) throw new Error("Update B6neo Open to run Balance Only.");
    const body = new Uint8Array(16);
    body.set([1, chemistry, cells, profile.codes.indexOf(mode)]);
    body[14] = 1;
    return {command: commands.start, body};
  }
  const fields = programFields(chemistry, mode);
  for (const {id, range, label} of fields) {
    if (!inRange(values[id], range)) throw new Error(`${label} is outside its allowed range.`);
  }

  const target = values.target;
  const current = values["current-setpoint"];
  if (dc) {
    if (!programOptions) throw new Error("Update B6neo Open to run DC Power over USB.");
    const body = new Uint8Array(6);
    body.set([1, 1]);
    const view = new DataView(body.buffer);
    view.setUint16(2, target);
    view.setUint16(4, current);
    return {command: commands.programOptions, body};
  }

  const discharge = mode === "discharge";
  const storage = mode === "storage";
  const body = new Uint8Array(16);
  body.set([1, chemistry, cells, profile.codes.indexOf(mode), discharge ? 0 : current / 100,
    discharge ? current / 100 : (values["discharge-current"] ?? 0) / 100]);
  const view = new DataView(body.buffer);
  if (discharge || storage) view.setUint16(6, target);
  else if (values["discharge-target"] != null) view.setUint16(6, values["discharge-target"]);
  if (!discharge) view.setUint16(8, Math.abs(target));
  if (programOptions) {
    body[10] = values["cycle-count"] ?? 0;
    body[11] = values["cycle-rest"] ?? 0;
    body[14] = 1; // An explicit battery start can leave DC Power mode.
  }
  return {command: commands.start, body};
}

export function encode(command, body = [], size = 64) {
  if (body.length > 28 || body.length + 4 > size) throw new Error("HID report is too long.");
  const report = new Uint8Array(size);
  report.set([0x0f, body.length + 2, command]);
  report.set(body, 3);
  report[body.length + 3] = report.subarray(2, body.length + 3).reduce((sum, byte) => sum + byte, 0) & 0xff;
  return report;
}

export function decode(report) {
  const bytes = new Uint8Array(report.buffer, report.byteOffset, report.byteLength);
  const length = bytes[1] + 2;
  if (bytes[0] !== 0x0f || !Number.isInteger(length) || length < 4 || length > 32 || length > bytes.length)
    throw new Error("Invalid HID frame.");
  const checksum = bytes.subarray(2, length - 1).reduce((sum, byte) => sum + byte, 0) & 0xff;
  if (checksum !== bytes[length - 1]) throw new Error("Invalid HID checksum.");
  return {command: bytes[2], body: new DataView(bytes.buffer, bytes.byteOffset + 3, length - 4)};
}

function channel(body, length) {
  if (body.byteLength !== length || body.getUint8(0) !== 1) throw new Error("Unrecognized reply format.");
}

export function identity(body) {
  channel(body, 18);
  const model = new TextDecoder().decode(new Uint8Array(body.buffer, body.byteOffset + 2, 6));
  if (model !== runtimeModel && model !== legacyModel) throw new Error("The device reported an unknown model.");
  const version = `${body.getUint8(13)}.${String(body.getUint8(14)).padStart(2, "0")}`;
  return {model, version};
}

export function snapshot(body) {
  channel(body, 26);
  const mask = body.getUint8(3);
  if (mask & ~0x3f) throw new Error("Invalid cell mask.");
  return {
    state: body.getUint8(1), fault: body.getUint8(2),
    input: body.getUint16(4, true) || null, output: body.getUint16(6, true) || null,
    current: body.getInt16(8, true), signedCurrent: true,
    cells: Array.from({length: 6}, (_, i) => mask & (1 << i) ? body.getUint16(10 + 2 * i, true) : null),
  };
}

export function status(body) {
  channel(body, 26);
  const workState = body.getUint8(1);
  const state = workStates[workState];
  if (state == null) throw new Error("Unknown device status.");
  const temp = body.getUint8(11);
  return {
    state, fault: workState === 4 ? body.getUint16(2) : 0,
    input: null, output: body.getUint16(6) || null,
    current: body.getUint16(8), signedCurrent: false,
    cells: Array.from({length: 6}, (_, i) => body.getUint16(14 + 2 * i) || null),
    capacity: workState === 4 ? null : body.getUint16(2), seconds: body.getUint16(4),
    temperature: temp === 0x80 ? null : temp, resistance: body.getUint16(12) || null,
  };
}

export async function identifyTelemetry(transport) {
  const {model, version} = identity(await transport.request(commands.identity, [1]));
  let reading;
  try {
    reading = status(await transport.request(commands.status, [1]));
  } catch (error) {
    if (model === legacyModel) {
      throw new Error(`V${version} detected. The Updating Wizard does not provide live readings.`);
    }
    throw new Error(`The B6neo reported V${version} without live readings.`, {cause: error});
  }
  if (model === legacyModel && version === "2.17") return {version, extended: false, reading};
  const enriched = await withSnapshot(transport, reading);
  return {version, extended: enriched.signedCurrent, reading: enriched};
}

async function withSnapshot(transport, reading) {
  try {
    return {...reading, ...snapshot(await transport.request(commands.snapshot, [], 400))};
  } catch {
    // The ChargerMaster status remains usable when the extension is unavailable.
    return reading;
  }
}

export async function readTelemetry(transport, extended) {
  const reading = status(await transport.request(commands.status, [1]));
  return extended ? withSnapshot(transport, reading) : reading;
}

export async function readResistance(transport, start = false) {
  const body = await transport.request(commands.resistance, start ? [1, 1] : [1], 450);
  channel(body, 19);
  const flags = body.getUint8(1);
  const mask = body.getUint8(6);
  const outcome = ["idle", "done", "failed", "aborted"][body.getUint8(4)];
  if (flags & ~7 || mask & ~0x3f || !outcome)
    throw new Error("Invalid IR measurement reply.");
  return {
    ready: Boolean(flags & 1), measuring: Boolean(flags & 2), accepted: Boolean(flags & 4),
    sequence: body.getUint16(2, true), outcome, fault: body.getUint8(5),
    cells: Array.from({length: 6}, (_, index) => mask & (1 << index) ? body.getUint16(7 + 2 * index, true) : null),
  };
}

export function program(body) {
  channel(body, 10);
  const chemistry = body.getUint8(2);
  const profile = profiles[chemistry];
  if (!profile?.codes) return null;
  const mode = profile.codes[body.getUint8(4)];
  return {chemistry, cells: body.getUint8(3), mode, label: modeLabel(profile, mode),
    balanceOnlySupported: Boolean(body.getUint8(7) & 1),
    balanceOnlyMultiChemistry: Boolean(body.getUint8(7) & 2),
    chargeCurrent: body.getUint8(5) * 100, dischargeCurrent: body.getUint8(6) * 100};
}

export async function readProgramOptions(transport) {
  const body = await transport.request(commands.programOptions, [1], 450);
  channel(body, 8);
  return {dcSelected: Boolean(body.getUint8(1)), cycleCount: body.getUint8(2), cycleRest: body.getUint8(3),
    dcVoltage: body.getUint16(4), dcCurrent: body.getUint16(6)};
}

export function assertAck(body, command) {
  channel(body, 2);
  if (body.getUint8(1) !== (command === commands.stop ? 1 : 0))
    throw new Error("The device rejected the command.");
}

export class HidTransport {
  constructor(device) {
    this.device = device;
    this.pending = null;
    const collection = device.collections?.find(item => item.usagePage === HID_FILTER.usagePage && item.usage === HID_FILTER.usage);
    const output = collection?.outputReports?.find(item => item.reportId === 0) ?? collection?.outputReports?.[0];
    this.outputId = output?.reportId ?? 0;
    const bits = output?.items?.reduce((total, item) => total + item.reportSize * item.reportCount, 0);
    this.outputSize = bits ? Math.ceil(bits / 8) : this.outputId === 0 ? 64 : 32;
    const input = collection?.inputReports?.map(report => report.reportId);
    this.inputIds = new Set(input?.length ? input : [0, 1]);
    this.onReport = event => {
      if (!this.inputIds.has(event.reportId) || !this.pending) return;
      try {
        const result = decode(event.data);
        if (result.command === this.pending.command) this.pending.finish(null, result.body);
      } catch (error) {
        if (event.data.byteLength >= 3 && event.data.getUint8(2) === this.pending.command)
          this.pending.finish(error);
      }
    };
  }

  async open() {
    await this.device.open();
    this.device.addEventListener("inputreport", this.onReport);
  }

  request(command, body, timeout = 850) {
    if (this.pending) throw new Error("A USB request is already in progress.");
    if (!this.device.opened) throw new Error("USB disconnected.");
    const report = encode(command, body, this.outputSize);
    return new Promise((resolve, reject) => {
      const finish = (error, result) => {
        if (this.pending?.finish !== finish) return;
        this.pending = null;
        clearTimeout(timer);
        if (error) reject(error);
        else resolve(result);
      };
      const timer = setTimeout(() => finish(new Error("No response from the B6neo.")), timeout);
      this.pending = {command, finish};
      this.device.sendReport(this.outputId, report).catch(error => finish(error));
    });
  }

  send(command, body) {
    if (this.pending) throw new Error("A USB request is already in progress.");
    if (!this.device.opened) throw new Error("USB disconnected.");
    return this.device.sendReport(this.outputId, encode(command, body, this.outputSize));
  }

  async close() {
    this.device.removeEventListener("inputreport", this.onReport);
    this.pending?.finish(new Error("USB disconnected."));
    if (this.device.opened) await this.device.close();
  }
}
