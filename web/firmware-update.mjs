import {decode, encode, identity} from "./protocol.mjs";

const appBase = 0x0800c000;
const vectorBytes = 304;
const stackTop = 0x2000ef58;
export const firmwareMaxBytes = 0x08060d0c - appBase;
export const wizardFilter = {vendorId: 0, productId: 1};
const reportBytes = 64;
const blockBytes = 1024;
const dataBytes = 31;
const reportsPerBlock = Math.ceil(blockBytes / dataBytes);

export function validateFirmware(bytes) {
  if (bytes.byteLength <= vectorBytes || bytes.byteLength > firmwareMaxBytes || bytes.byteLength % 4)
    throw new Error("The file does not fit the B6neo application partition.");

  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const handlerAddress = address => (address & 1) && address >= appBase + vectorBytes && address < appBase + bytes.length;
  if (view.getUint32(0, true) !== stackTop || !handlerAddress(view.getUint32(4, true)))
    throw new Error("Invalid B6neo application entry point.");

  for (let offset = 8; offset < vectorBytes; offset += 4) {
    const vector = view.getUint32(offset, true);
    if (vector && !handlerAddress(vector)) throw new Error("The vector table contains an invalid address.");
  }

  // The application builds store the runtime identity template in flash.
  const decoder = new TextDecoder();
  for (let offset = vectorBytes; offset + 18 <= bytes.length; offset++) {
    if (bytes[offset] !== 1 || bytes[offset + 1] !== 0 || ![0x42, 0x31].includes(bytes[offset + 2])) continue;
    if (bytes[offset + 8] !== 1 || view.getUint32(offset + 9) !== 0 ||
        bytes[offset + 15] !== 1 || bytes[offset + 16] !== 0 || bytes[offset + 17] !== 0) continue;
    const model = decoder.decode(bytes.subarray(offset + 2, offset + 8));
    if (model === "B6OPEN" || model === "100198")
      return identity(new DataView(bytes.buffer, bytes.byteOffset + offset, 18));
  }

  throw new Error("Select a .bin file from a B6neo Open build or release.");
}

export class WizardTransport {
  constructor(device) {
    this.device = device;
    this.pending = null;
    this.onReport = event => {
      if (event.reportId !== 0 || !this.pending) return;
      const data = new Uint8Array(event.data.buffer, event.data.byteOffset, event.data.byteLength);
      if (data[0] === 3) return; // Data-report replies do not acknowledge blocks.
      if (data.length !== reportBytes) {
        this.pending.reject(new Error("Invalid HID reply from the Updating Wizard."));
        return;
      }
      this.pending.receive(data);
    };
  }

  async open() {
    await this.device.open();
    this.device.addEventListener("inputreport", this.onReport);
  }

  async close() {
    this.device.removeEventListener("inputreport", this.onReport);
    this.pending?.reject(new Error("Updating Wizard disconnected."));
    if (this.device.opened) await this.device.close();
  }

  send(payload) {
    if (!this.device.opened) throw new Error("Updating Wizard disconnected.");
    const frame = new Uint8Array(reportBytes);
    frame.set(payload);
    return this.device.sendReport(0, frame);
  }

  async exchange(payload, accept, timeout = 5000) {
    if (this.pending) throw new Error("An Updating Wizard request is already in progress.");
    let timer;
    const reply = new Promise((resolve, reject) => {
      this.pending = {reject, receive(data) {
        try {
          if (accept(data)) resolve(data);
        } catch (error) {
          reject(error);
        }
      }};
      timer = setTimeout(() => reject(new Error("No confirmation from the Updating Wizard.")), timeout);
    });
    try {
      const [, data] = await Promise.all([Promise.resolve().then(() => this.send(payload)), reply]);
      return data;
    } finally {
      clearTimeout(timer);
      this.pending = null;
    }
  }
}

function expectCommand(data, command) {
  if (data[0] !== command) throw new Error("Unexpected reply from the Updating Wizard.");
}

export async function verifyWizard(transport) {
  const frame = await transport.exchange(encode(0x57, [1]), data => data[0] === 0x0f);
  const decoded = decode(frame);
  if (decoded.command !== 0x57) throw new Error("The Updating Wizard did not identify the device.");
  const info = identity(decoded.body);
  if (info.model !== "100198") throw new Error("Select the B6neo in Updating Wizard mode.");
  await transport.exchange([0], data => {
    if (data[0] !== 0 || data[1] !== 0x10 || data[2] !== 0x55 || data[3] !== 0x55 || data[4] !== 0x55)
      throw new Error("The B6neo must show Updating Wizard / Waiting.");
    return true;
  });
  return info;
}

export async function transferFirmware(transport, image, progress = () => {}) {
  validateFirmware(image);
  await verifyWizard(transport);

  const size = image.length;
  const start = new Uint8Array(9);
  start[0] = 1;
  const args = new DataView(start.buffer);
  args.setUint32(1, size);
  args.setUint32(5, image.reduce((sum, byte) => sum + byte, 0));
  await transport.exchange(start, data => {
    expectCommand(data, 1);
    if (!start.subarray(0, 8).every((byte, index) => data[index] === byte))
      throw new Error("The Updating Wizard rejected the transfer.");
    return true;
  });

  for (let offset = 0; offset < size; offset += blockBytes) {
    const block = image.subarray(offset, offset + blockBytes);
    const header = new Uint8Array(7);
    const view = new DataView(header.buffer);
    header[0] = 2;
    view.setUint32(1, offset);
    view.setUint16(5, block.length);
    await transport.exchange(header, data => {
      expectCommand(data, 2);
      const confirmed = new DataView(data.buffer, data.byteOffset, data.byteLength).getUint32(1);
      if (confirmed !== offset || data[7] !== 1)
        throw new Error(`The Updating Wizard rejected block ${offset / blockBytes + 1}.`);
      return true;
    });

    const payload = new Uint8Array(dataBytes + 1);
    payload[0] = 3;
    for (let index = 0; index < reportsPerBlock; index++) {
      payload.fill(0, 1);
      payload.set(block.subarray(index * dataBytes, (index + 1) * dataBytes), 1);
      await transport.send(payload);
    }
    progress(offset + block.length, size);
  }

  await transport.exchange([4], data => {
    expectCommand(data, 4);
    if (data[2] !== 0) return false;
    if (data[1] !== 1) throw new Error("The Updating Wizard did not confirm the firmware.");
    return true;
  }, 30000);

  try {
    await transport.send([5]);
    return {restartSent: true};
  } catch {
    return {restartSent: false};
  }
}
