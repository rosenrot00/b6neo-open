const voltage = value => Number.isFinite(value) && value > 0 ? value : null;

export function voltageSample(reading, time = performance.now(), timestamp = Date.now()) {
  const input = voltage(reading.input);
  const pack = voltage(reading.output);
  const cells = Array.from({length: 6}, (_, index) => voltage(reading.cells[index]));
  return input || pack || cells.some(value => value != null) ? {time, timestamp, input, pack, cells} : null;
}

const csvVolts = millivolts => millivolts == null ? "" : (millivolts / 1000).toFixed(3);

export function voltageCsv(samples, startTime) {
  const header = "timestamp_utc,elapsed_s,input_v,pack_v,cell_1_v,cell_2_v,cell_3_v,cell_4_v,cell_5_v,cell_6_v";
  const rows = samples.map(sample => [
    new Date(sample.timestamp).toISOString(), ((sample.time - startTime) / 1000).toFixed(3),
    ...[sample.input, sample.pack, ...sample.cells].map(csvVolts),
  ].join(","));
  return [header, ...rows, ""].join("\r\n");
}

export const voltageSeries = {
  pack: [{name: "Battery", color: "#69dfbc", value: sample => sample.pack}],
  input: [{name: "Input", color: "#8fb5ff", value: sample => sample.input}],
  cells: ["#69dfbc", "#8fb5ff", "#f2c877", "#c3a7ff", "#fa9eaa", "#9edee7"].map((color, index) => ({
    name: `C${index + 1}`, color, value: sample => sample.cells[index],
  })),
};
