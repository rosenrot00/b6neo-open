import assert from "node:assert/strict";
import {test} from "node:test";
import {commands, decode, encode, HidTransport, identifyTelemetry, program, programFields, readResistance, readTelemetry, startProgram, batteryPercent, dcPower, detectedCellCount} from "../web/protocol.mjs";
import {voltageCsv, voltageSample} from "../web/voltage-log.mjs";

test("battery level follows the firmware's voltage estimate and 5% steps", () => {
  const lipo4s = {chemistry: 0, cells: 4};
  const reading = {output: 16800, cells: [3762, 3769, 3771, 3766, null, null]};
  assert.equal(batteryPercent(reading, lipo4s), 65);
  assert.equal(batteryPercent({output: 14400, cells: [3762, null, 3771, 3766]}, lipo4s), 50);
  assert.equal(batteryPercent({output: 10000}, lipo4s), 0);
  assert.equal(batteryPercent({output: 18000}, lipo4s), 100);
  assert.equal(batteryPercent({output: 1240}, {chemistry: 4, cells: 1}), 55);
  assert.equal(batteryPercent(reading, {chemistry: 7, cells: 4}), null);
  assert.equal(batteryPercent(reading, {chemistry: dcPower, cells: 4}), null);
  assert.equal(batteryPercent({output: null, cells: reading.cells}, lipo4s), null);
  assert.equal(batteryPercent(reading, null), null);
});

function identity(major, minor, model = "100198") {
  const catalog = [...new TextEncoder().encode(model), 1, 0, 0, 0, 0, major, minor, 1, 0];
  const check = (-catalog.reduce((sum, value) => sum + value, 0)) & 0xff;
  return new DataView(Uint8Array.of(1, 0, ...catalog, check).buffer);
}

function status() {
  const body = new DataView(new ArrayBuffer(26));
  body.setUint8(0, 1);
  body.setUint8(1, 1);
  body.setUint16(2, 25);
  body.setUint16(4, 150);
  body.setUint16(6, 7625);
  body.setUint16(8, 550);
  body.setUint8(11, 33);
  body.setUint16(14, 3810);
  body.setUint16(16, 3815);
  return body;
}

function snapshot() {
  const body = new DataView(new ArrayBuffer(26));
  body.setUint8(0, 1);
  body.setUint8(1, 3);
  body.setUint8(3, 3);
  body.setUint16(4, 15600, true);
  body.setUint16(6, 7630, true);
  body.setInt16(8, -550, true);
  body.setUint16(10, 3811, true);
  body.setUint16(12, 3819, true);
  return body;
}

function replies(responses) {
  const seen = [];
  return {seen, async request(command) {
    seen.push(command);
    if (!responses.has(command)) throw new Error("Keine Antwort vom B6neo.");
    return responses.get(command);
  }};
}

test("V2.17 identity without a runtime status is not accepted as telemetry", async () => {
  const transport = replies(new Map([[commands.identity, identity(2, 17)]]));
  await assert.rejects(identifyTelemetry(transport), /V2\.17.*Updating Wizard/);
  assert.deepEqual(transport.seen, [commands.identity, commands.status]);
});

test("the B6neo Open model supports live control independently of the version number", async () => {
  const transport = replies(new Map([
    [commands.identity, identity(2, 17, "B6OPEN")], [commands.status, status()], [commands.snapshot, snapshot()],
  ]));
  const {version, extended, reading} = await identifyTelemetry(transport);
  assert.equal(version, "2.17");
  assert.equal(extended, true);
  assert.equal(reading.current, -550);
});

test("a 2.18 wizard and an unrelated model are not treated as B6neo Open", async () => {
  const wizard = replies(new Map([[commands.identity, identity(2, 18)]]));
  await assert.rejects(identifyTelemetry(wizard), /V2\.18.*Updating Wizard/);
  assert.deepEqual(wizard.seen, [commands.identity, commands.status]);
  const other = replies(new Map([[commands.identity, identity(2, 18, "100202")]]));
  await assert.rejects(identifyTelemetry(other), /unknown model/);
  assert.deepEqual(other.seen, [commands.identity]);
});

test("a valid ChargerMaster status supplies pack and cell data without the extension", async () => {
  const transport = replies(new Map([[commands.identity, identity(2, 17)], [commands.status, status()]]));
  const {extended, reading} = await identifyTelemetry(transport);
  assert.equal(extended, false);
  assert.equal(reading.input, null);
  assert.equal(reading.output, 7625);
  assert.deepEqual(reading.cells, [3810, 3815, null, null, null, null]);
  assert.equal(reading.signedCurrent, false);
  assert.deepEqual(transport.seen, [commands.identity, commands.status]);
});

test("the extension adds input voltage and signed current and falls back to common data on timeout", async () => {
  const common = status();
  const transport = replies(new Map([
    [commands.identity, identity(2, 18)], [commands.status, common], [commands.snapshot, snapshot()],
  ]));
  const {version, extended, reading} = await identifyTelemetry(transport);
  assert.equal(version, "2.18");
  assert.equal(extended, true);
  assert.equal(reading.input, 15600);
  assert.equal(reading.output, 7630);
  assert.equal(reading.current, -550);
  assert.equal(reading.seconds, 150);
  const fallback = await readTelemetry(replies(new Map([[commands.status, common]])), true);
  assert.equal(fallback.output, 7625);
  assert.equal(fallback.input, null);
  assert.equal(fallback.signedCurrent, false);
});

test("numbered output and input reports use the negotiated report ID and width", async () => {
  const device = new EventTarget();
  device.opened = true;
  device.open = async () => {};
  device.close = async () => { device.opened = false; };
  device.collections = [{usagePage: 0xff00, usage: 1, inputReports: [{reportId: 1}],
    outputReports: [{reportId: 1, items: [{reportSize: 8, reportCount: 32}]}]}];
  device.sendReport = async (id, bytes) => {
    assert.equal(id, 1);
    assert.equal(bytes.length, 32);
    assert.equal(decode(bytes).command, commands.status);
    const response = encode(commands.status, new Uint8Array(status().buffer), 32);
    device.dispatchEvent(Object.assign(new Event("inputreport"), {reportId: 1, data: new DataView(response.buffer)}));
  };
  const transport = new HidTransport(device);
  await transport.open();
  assert.equal((await transport.request(commands.status, [1])).getUint16(6), 7625);
  await transport.close();
});

test("program labels distinguish the different mode IDs used by lithium, nickel and lead batteries", () => {
  const reply = (chemistry, modeId) => new DataView(Uint8Array.of(1, 1, chemistry, 3, modeId, 3, 5, 0, 1, 1).buffer);
  assert.deepEqual(program(reply(1, 2)), {chemistry: 1, cells: 3, mode: "discharge", label: "Discharge",
    balanceOnlySupported: false, balanceOnlyMultiChemistry: false, chargeCurrent: 300, dischargeCurrent: 500});
  assert.equal(program(reply(4, 3)).label, "Re-Peak");
  assert.equal(program(reply(6, 1)).mode, "discharge");
  assert.equal(program(reply(0, 0)).label, "Balance Charge");
  assert.equal(program(reply(99, 1)), null);
});

test("Balance Only requests shunts only and requires matching firmware and cell count", () => {
  const settings = {chemistry: 0, cells: 4, mode: "balanceOnly", values: {}, balanceOnlySupported: true};
  const reply = new DataView(Uint8Array.of(1, 1, 0, 4, 6, 3, 5, 1, 1, 1).buffer);
  assert.equal(program(reply).label, "Balance Only");
  assert.equal(program(reply).balanceOnlySupported, true);
  assert.deepEqual(programFields(0, "balanceOnly"), []);
  const {command, body} = startProgram(settings);
  assert.equal(command, commands.start);
  assert.deepEqual([...body], [1, 0, 4, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0]);
  assert.throws(() => startProgram({...settings, cells: 1}), /at least two/);
  assert.throws(() => startProgram({...settings, balanceOnlySupported: false}), /Update/);
  for (const chemistry of [1, 2, 3, 7]) {
    assert.equal(startProgram({...settings, chemistry}).body[3], 6);
    const profile = new DataView(Uint8Array.of(1, 1, chemistry, 4, 6, 0, 0, 3, 1, 1).buffer);
    assert.equal(program(profile).label, "Balance Only");
    assert.equal(program(profile).balanceOnlyMultiChemistry, true);
  }
  for (const chemistry of [4, 5, 6])
    assert.throws(() => startProgram({...settings, chemistry}), /battery type/);
});

test("the resistance query separates triggering a measurement from reading cell values", async () => {
  const body = new DataView(new ArrayBuffer(19));
  body.setUint8(0, 1);
  body.setUint8(1, 5);
  body.setUint16(2, 257, true);
  body.setUint8(4, 1);
  body.setUint8(6, 5);
  body.setUint16(7, 93, true);
  body.setUint16(11, 300, true);
  const transport = {async request(command, args) {
    assert.equal(command, commands.resistance);
    assert.deepEqual(args, [1, 1]);
    return body;
  }};
  assert.deepEqual(await readResistance(transport, true), {
    ready: true, measuring: false, accepted: true, sequence: 257, outcome: "done",
    fault: 0, cells: [93, null, 300, null, null, null],
  });
  body.setUint8(6, 0x80);
  await assert.rejects(readResistance(transport, true), /Invalid IR measurement reply/);
});

test("nickel cycles encode both current limits, cutoff, count and rest", () => {
  const values = {"target": -6, "current-setpoint": 500, "discharge-current": 400,
    "discharge-target": 900, "cycle-count": 3, "cycle-rest": 20};
  const {command, body} = startProgram({chemistry: 4, cells: 6, mode: "cycleCD", values, programOptions: {}});
  assert.equal(command, commands.start);
  assert.deepEqual([...body], [1, 4, 6, 4, 5, 4, 3, 132, 0, 6, 3, 20, 0, 0, 1, 0]);
  const legacy = startProgram({chemistry: 4, cells: 6, mode: "cycleCD", values});
  assert.deepEqual([...legacy.body.slice(10)], [0, 0, 0, 0, 0, 0]);
  const repeak = programFields(5, "repeak");
  assert(repeak.some(field => field.id === "cycle-rest"));
  assert(!repeak.some(field => field.id === "cycle-count"));
});

test("storage and DC Power have independent setpoints and the expected USB formats", () => {
  const {body} = startProgram({chemistry: 0, cells: 4, mode: "storage",
    values: {target: 3850, "current-setpoint": 300, "discharge-current": 200}});
  assert.deepEqual([...body.slice(3, 10)], [3, 3, 2, 15, 10, 15, 10]);
  const dc = {chemistry: dcPower, values: {target: 12000, "current-setpoint": 1300}};
  assert.throws(() => startProgram(dc), /Update B6neo Open/);
  const result = startProgram({...dc, programOptions: {}});
  assert.equal(result.command, commands.programOptions);
  assert.deepEqual([...result.body], [1, 1, 46, 224, 5, 20]);
  assert.deepEqual(programFields(dcPower).map(field => field.range.initial), [5000, 1000]);
});

test("Balance Only uses the detected contiguous cell count", () => {
  const cells = detectedCellCount([3300, 3300, 3700, 3800, null, null]);
  assert.equal(cells, 4);
  const request = startProgram({chemistry: 0, cells, mode: "balanceOnly", balanceOnlySupported: true});
  assert.equal(request.body[2], 4);
  assert.equal(detectedCellCount([3300, null, 3700, 3800, null, null]), 0);
  assert.equal(detectedCellCount(null), 0);
});

test("CSV records monotonic elapsed time, millivolt precision, and blank unavailable voltages", () => {
  const timestamp = Date.parse("2026-12-05T10:00:00.000Z");
  const sample = voltageSample({input: null, output: 7625, cells: [3810, 3815, 0]}, 1250, timestamp);
  const [header, row] = voltageCsv([sample], 1000).trimEnd().split("\r\n");
  assert.equal(header.split(",").length, 10);
  assert.equal(row, "2026-12-05T10:00:00.000Z,0.250,,7.625,3.810,3.815,,,,");
  assert.equal(voltageSample({input: null, output: 0, cells: []}, 0, timestamp), null);
});
