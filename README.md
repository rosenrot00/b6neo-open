# B6neo Open

B6neo Open is replacement firmware for the **SkyRC B6neo (SK-100198)**. Its
three-button interface supports charge, Balance Charge, Balance Only, discharge,
storage and DC power programs. The display shows live current, transferred
capacity, individual cell voltages and internal resistance.

[Download firmware](https://github.com/rosenrot00/b6neo-open/releases/latest)\
[Install](#install-b6neo-open)\
[Restore SkyRC firmware](#restore-the-skyrc-firmware)

## Release changes

<table>
  <thead>
    <tr>
      <th scope="col" align="left" width="115">Release</th>
      <th scope="col" align="left" width="100%">Changes</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td><a href="https://github.com/rosenrot00/b6neo-open/releases/tag/v7.01">v7.01</a></td>
      <td>Balance Only with automatic cell detection, faster navigation, and saved live current adjustments. Adds tighter cell overvoltage protection, live USB-PD power tracking, automatic settings compaction, and reliable 100 mA charge completion.</td>
    </tr>
    <tr>
      <td><a href="https://github.com/rosenrot00/b6neo-open/releases/tag/v7.00">v7.00</a></td>
      <td>Initial release.</td>
    </tr>
  </tbody>
</table>

## On-device screens

| Program | Activity |
| --- | --- |
| ![Program settings for a 4S LiPo balance charge](docs/screenshots/firmware-program.png) | ![Charging activity with input voltage, battery state, current and capacity](docs/screenshots/firmware-activity.png) |

| Cells | Settings |
| --- | --- |
| ![Individual cell voltages, internal resistances and voltage spread](docs/screenshots/firmware-cells.png) | ![Device settings with the System upgrade action and firmware version](docs/screenshots/firmware-settings.png) |

Screens rendered by the firmware at the native 160 × 128 resolution, enlarged
for readability. Measurements are simulated. Hardware validation is ongoing.

## Restore the SkyRC firmware

1. Stop any running program and disconnect the battery. With the charger off,
   hold **+** and **−** while connecting USB-C to your computer. Release the
   buttons when **Updating Wizard** appears.
2. Open SkyRC ChargerMaster and check for a new firmware version.
3. Select **Update** when it becomes available. Keep USB connected until
   ChargerMaster confirms the update, then start the charger normally.

The Wizard uses the SkyRC identity saved on the device. ChargerMaster enables
**Update** when SkyRC offers a newer version than the one reported by the
Wizard. For example, the Wizard can report **2.17** while SkyRC offers **2.18**.
If the Wizard already reports the newest available version, the button stays
disabled.

## Web interface

The optional local dashboard controls B6neo Open over USB. Use it to configure
programs, start or stop a run, monitor readings and save voltage traces as CSV.

The hosted dashboard is available at
[rosenrot00.github.io/b6neo-open](https://rosenrot00.github.io/b6neo-open/).

For local use, serve the dashboard from the repository root and open
[http://localhost:8000](http://localhost:8000/) in desktop Chrome or Edge.
Select **Connect USB** to control a charger running B6neo Open.

```sh
python3 -m http.server 8000 --bind 127.0.0.1 --directory web
```

### Install B6neo Open

1. Download the `.bin` from the [latest release](https://github.com/rosenrot00/b6neo-open/releases/latest).
2. With the battery disconnected and the charger off, hold **+** and **−**
   while connecting USB-C. Wait for **Updating Wizard**.
3. In the dashboard, select **Firmware**, choose the downloaded or built `.bin` file, then click
   **Select Wizard over USB**. Choose the charger in the browser's device dialog.
4. Click **Install** and keep USB connected until the dashboard confirms the
   transfer. Start the charger normally if it powers off after the update.

![Web dashboard showing charging activity and a voltage trace with simulated data](docs/screenshots/web-dashboard.png)
