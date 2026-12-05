import {firmwareMaxBytes, validateFirmware, verifyWizard, transferFirmware, wizardFilter, WizardTransport} from "./firmware-update.mjs";

export function installFirmwareDialog(hid, runtime, enterWizard) {
  const $ = id => document.getElementById(id);
  const dialog = $("firmware-dialog");
  const fileInput = $("firmware-file");
  const bar = $("firmware-progress");
  const message = $("firmware-status");
  let image;
  let loader;
  let busy = false;
  let transferring = false;
  let completed = false;

  function status(text, error = false) {
    message.textContent = text;
    message.dataset.kind = error ? "error" : "";
  }

  function render() {
    const {connected, idle, connecting, running} = runtime();
    $("open-firmware").disabled = !hid;
    fileInput.disabled = busy;
    $("firmware-close").disabled = busy;
    $("firmware-wizard").hidden = !connected;
    $("firmware-wizard").disabled = busy || !idle || !image;
    $("firmware-select-wizard").hidden = connected || Boolean(loader) || completed;
    $("firmware-select-wizard").disabled = busy || connecting || !image;
    $("firmware-install").disabled = busy || !image || !loader || connected || connecting;
    const help = transferring ? "Keep USB connected until the transfer is confirmed."
      : completed ? "Update complete."
        : loader ? "Updating Wizard connected."
          : connected ? idle ? "Select the firmware and open the Updating Wizard."
            : "Open the Updating Wizard while the B6neo is idle."
            : "Hold + and − while connecting USB-C to open the Updating Wizard.";
    $("firmware-help").textContent = running && !transferring
      ? "Stop the running program before updating." : help;
  }

  async function closeLoader() {
    const previous = loader;
    loader = null;
    try { await previous?.close(); }
    catch { /* The Updating Wizard may already have disconnected. */ }
  }

  $("open-firmware").addEventListener("click", () => {
    completed = false;
    bar.hidden = true;
    status("");
    render();
    dialog.showModal();
  });
  $("firmware-close").addEventListener("click", () => dialog.close());
  dialog.addEventListener("cancel", event => {
    if (busy) event.preventDefault();
  });
  dialog.addEventListener("close", () => { void closeLoader(); });

  fileInput.addEventListener("change", async () => {
    image = null;
    completed = false;
    bar.hidden = true;
    $("firmware-file-info").textContent = "";
    status("");
    const [file] = fileInput.files;
    if (!file) { render(); return; }
    busy = true;
    render();
    try {
      if (file.size > firmwareMaxBytes) throw new Error("The file is too large for the B6neo application partition.");
      const bytes = new Uint8Array(await file.arrayBuffer());
      const {version} = validateFirmware(bytes);
      image = bytes;
      $("firmware-file-info").textContent = `V${version} / ${Math.ceil(file.size / 1024)} KiB`;
    } catch (error) {
      status(error.message, true);
    } finally {
      busy = false;
      render();
    }
  });

  $("firmware-wizard").addEventListener("click", async () => {
    busy = true;
    render();
    status("Opening Updating Wizard…");
    try {
      await enterWizard();
      status("Select the B6neo once it shows Updating Wizard / Waiting.");
    } catch (error) {
      status(error.message, true);
    } finally {
      busy = false;
      render();
    }
  });

  $("firmware-select-wizard").addEventListener("click", async () => {
    busy = true;
    render();
    status("");
    let candidate;
    try {
      const [device] = await hid.requestDevice({filters: [wizardFilter]});
      if (!device) return;
      candidate = new WizardTransport(device);
      await candidate.open();
      await verifyWizard(candidate);
      loader = candidate;
      status("Ready to install.");
    } catch (error) {
      if (candidate) {
        try { await candidate.close(); } catch { /* Device has already closed. */ }
      }
      status(error.message, true);
    } finally {
      busy = false;
      render();
    }
  });

  $("firmware-install").addEventListener("click", async () => {
    if (!image || !loader || busy || runtime().connected) return;
    busy = transferring = true;
    bar.value = 0;
    bar.hidden = false;
    render();
    status("Checking the connection…");
    try {
      const {restartSent} = await transferFirmware(loader, image, (written, total) => {
        const percent = Math.floor(100 * written / total);
        bar.value = percent;
        status(percent === 100 ? "Waiting for transfer confirmation…" : `Transferring firmware: ${percent}%`);
      });
      completed = true;
      status(restartSent
        ? "Firmware confirmed. Reconnect over USB when the B6neo returns to its normal menu."
        : "Firmware confirmed. Restart the B6neo on the device.");
    } catch (error) {
      status(`Update interrupted. ${error.message} Select the Updating Wizard again to retry.`, true);
    } finally {
      await closeLoader();
      busy = transferring = false;
      render();
    }
  });

  hid?.addEventListener("disconnect", event => {
    if (loader?.device !== event.device) return;
    void closeLoader();
    if (!transferring && !completed) status("Updating Wizard disconnected.", true);
    render();
  });
  window.addEventListener("beforeunload", event => {
    if (transferring) event.preventDefault();
  });

  return render;
}
