# Button+ on ESPHome

The [Button+](https://button.plus/) wall switch running ESPHome instead of its stock MQTT firmware. The firmware only knows the hardware: screens, buttons, LEDs and backlights. What the screens say and what the buttons do is set from Home Assistant, by one blueprint automation per Button+.

![The display module and one bar, drawn by the device's web page](docs/screenshot.png)

The screens have a calm nightstand look: a large clock, two sensor values, and per button an icon, a label and a value. A button whose value reads as on is drawn in a warm accent colour; one that is off is grey.

| Module | Screens | Buttons | Other |
|---|---|---|---|
| Base (ESP32-S3, 16 MB) | | | STS35 temperature sensor |
| Display module | 320×240 ST7789V | 2, under the screen | |
| Bar module | 2× 160×80 ST7735 | 2, one at each end | 4 RGB LEDs, front and wall on each side |

Every button fires `press`, `double_press` and `long_press` as an event entity. While the backlight is off, a press only lights the screens for 10 seconds. The device's own web page draws the screens live above its entity list.

## What you need

- A Button+ with the display module and one or more bars.
- ESPHome 2026.11 or newer, from the Home Assistant app or the command line.
- Home Assistant 2026.7 or newer, for the blueprint.
- A USB-C cable for the first flash.

## 1. Back up the stock firmware

Connect the Button+ over USB and save its flash. That way you can always go back:

```sh
esptool --port /dev/cu.usbmodem2101 read-flash 0 ALL buttonplus-stock.bin
```

The dump contains your Wi-Fi password and MQTT settings. Keep it private.

To go back to stock, write it again:

```sh
esptool --port /dev/cu.usbmodem2101 write-flash 0 buttonplus-stock.bin
```

## 2. Describe your modules

Copy `buttonplus.yaml` and the `packages/` folder to your ESPHome config folder. In `buttonplus.yaml`:

| Package | vars |
|---|---|
| `base` | `bar_count`: how many bars there are |
| `display` | `address`: the connector of the display module, J0..J3 = `0x20`..`0x23` |
| `bar1`, `bar2`, ... | `n`: the bar's number in LED-chain order; `address`: its connector |

Add `buttonplus_api_key`, `wifi_ssid`, `wifi_password` and `buttonplus_ap_password` to your `secrets.yaml`.

## 3. Flash

```sh
esphome run buttonplus.yaml
```

Pick the USB port the first time. After that, updates go over Wi-Fi. Home Assistant finds the device by itself.

## 4. Fill the screens from Home Assistant

Import the blueprint from [blueprint/buttonplus_device.yaml](blueprint/buttonplus_device.yaml) and create one automation from it per Button+:

![The blueprint in the automation editor, with the Device section open](docs/blueprint.png)

| Section | What |
|---|---|
| Device | The two backlight lights, and an entity whose brightness they follow, for example the room's lights |
| Button A–F | The button's event entity, a title, the entity its status follows, the texts and icons for on and off, and actions for press, double press and long press |
| Sensor values | Up to two sensors for the line under the clock, with an icon and optionally their unit |

![Button A: the display's left button plays sleep sounds on a speaker](docs/blueprint-button.png)

Each place on a screen is three text entities (`Label`, `Value` and `Icon`), so you can also fill them from your own automations instead.

Icons are Material Design Icon names such as `mdi:fan`. Only the icons listed in [icons.h](packages/buttonplus/icons.h) are built into the firmware. To add one, follow the note at the top of that file.

A value counts as off when it is empty or reads `Off`, `Uit`, `Closed`, `Dicht`, `Idle`, `Standby`, `Paused`, `Schedule`, `Eco` or `-`. Anything else counts as on. The list is `is_on()` in [icons.h](packages/buttonplus/icons.h).

## Hardware notes

The pinout was traced from the board, and [base.yaml](packages/buttonplus/base.yaml) lists it. Each module has an MCP23008 on the shared I²C bus. Through it the module reads its buttons and drives the chip select of its screens. All screens share one SPI bus and one D/C line. The main panel runs on `mipi_spi` with its own init sequence, so that its colours match the bars.
