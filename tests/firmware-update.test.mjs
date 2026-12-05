import assert from "node:assert/strict";
import {test} from "node:test";
import {encode} from "../web/protocol.mjs";
import {firmwareMaxBytes, validateFirmware, transferFirmware, WizardTransport} from "../web/firmware-update.mjs";

function firmware(model = "B6OPEN") {
  const image = new Uint8Array(1060);
  const view = new DataView(image.buffer);
  view.setUint32(0, 0x2000ef58, true);
  view.setUint32(4, 0x0800c131, true);
  const modelBytes = new TextEncoder().encode(model);
  image.set([1, 0, ...modelBytes, 1, 0, 0, 0, 0, 7, 0, 1, 0, 0], 400);
  image[1023] = 0xa1;
  image[1059] = 0xb2;
  return image;
}

class Wizard extends EventTarget {
  opened = false;
  commands = [];
  blocks = [];
  data = [];
  offset = 0;
  constructor(failure, model = "100198") {
    super();
    this.failure = failure;
    this.model = model;
  }

  async open() { this.opened = true; }
  async close() { this.opened = false; }

  reply(data) {
    const frame = new Uint8Array(64);
    frame.set(data);
    this.dispatchEvent(Object.assign(new Event("inputreport"), {reportId: 0, data: new DataView(frame.buffer)}));
  }

  async sendReport(reportId, frame) {
    assert.equal(reportId, 0);
    assert.equal(frame.length, 64);
    const bytes = new DataView(frame.buffer);
    const command = frame[0];
    this.commands.push(command);
    if (command === 0x0f) {
      const model = new TextEncoder().encode(this.model);
      this.reply(encode(0x57, [1, 0, ...model, 1, 0, 0, 0, 0, 2, 17, 1, 0, 0]));
    } else if (command === 0) {
      this.reply(this.failure === 0 ? [0] : [0, 0x10, 0x55, 0x55, 0x55]);
    } else if (command === 1) {
      this.total = bytes.getUint32(1);
      this.checksum = bytes.getUint32(5);
      this.reply(this.failure === 1 ? [1] : frame.subarray(0, 8));
    } else if (command === 2) {
      this.offset = bytes.getUint32(1);
      const size = bytes.getUint16(5);
      this.blocks.push({offset: this.offset, size});
      this.data.push([]);
      this.reply([...frame.slice(0, 7), this.failure === 2 ? 0 : 1]);
    } else if (command === 3) {
      this.data.at(-1).push(...frame.slice(1, 32));
      this.reply([3]);
    } else if (command === 4) {
      this.reply([4, 0, 1]);
      this.reply([4, this.failure === 4 ? 0 : 1, 0]);
    }
  }
}

test("image validation checks size, vector addresses and the application's own identity", () => {
  assert.deepEqual(validateFirmware(firmware()), {model: "B6OPEN", version: "7.00"});
  assert.equal(validateFirmware(firmware("100198")).model, "100198");
  assert.throws(() => validateFirmware(new Uint8Array(firmwareMaxBytes + 4)), /application partition/);
  assert.throws(() => validateFirmware(firmware("100202")), /B6neo Open build/);
  const bad = firmware();
  new DataView(bad.buffer).setUint32(4, 0x0800726d, true);
  assert.throws(() => validateFirmware(bad), /application entry point/);
});

test("the Wizard confirms identity, full and short blocks, and completion before reboot", async () => {
  const device = new Wizard();
  const transport = new WizardTransport(device);
  await transport.open();
  const image = firmware();
  const progress = [];
  assert.deepEqual(await transferFirmware(transport, image, written => progress.push(written)), {restartSent: true});
  assert.deepEqual(device.commands.slice(0, 4), [0x0f, 0, 1, 2]);
  assert.deepEqual(device.commands.slice(-2), [4, 5]);
  assert.equal(device.total, image.length);
  assert.equal(device.checksum, image.reduce((sum, byte) => sum + byte, 0));
  assert.deepEqual(device.blocks, [{offset: 0, size: 1024}, {offset: 1024, size: 36}]);
  assert.deepEqual(progress, [1024, 1060]);
  assert.deepEqual(device.data.map(data => data.length), [34 * 31, 34 * 31]);
  assert.deepEqual(Uint8Array.from(device.data.flatMap((data, index) => data.slice(0, device.blocks[index].size))), image);
  assert(device.data[1].slice(36).every(byte => byte === 0));
  await transport.close();
});

test("wrong identity and each invalid confirmation prevent subsequent update commands", async () => {
  for (const failure of [0, 1, 2, 4, "model"]) {
    const device = new Wizard(failure, failure === "model" ? "B6OPEN" : "100198");
    const transport = new WizardTransport(device);
    await transport.open();
    await assert.rejects(transferFirmware(transport, firmware()));
    assert.equal(device.commands.at(-1), failure === "model" ? 0x0f : failure);
    assert(!device.commands.includes(5));
    await transport.close();
  }
});
