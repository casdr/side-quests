# Wii dashboard

Home Assistant on the TV through a jailbroken Wii: lights, curtains, thermostat, speakers, weather and agenda as tiles, driven by the Wii Remote. Written in `no_std` Rust on top of libogc ([ogc-rs](https://github.com/rust-wii/ogc-rs)), drawing straight into the framebuffer. States arrive live over Home Assistant's websocket, and it updates itself over the air.

![The dashboard with the example dashboard.yaml](docs/screenshot.png)

| Wii Remote | Does |
|---|---|
| Point + A | Use the tile: light or switch on/off, curtains open/close/stop, run a scene or script; on a media player the music menu, on a thermostat the climate menu. On the weather bottom left: the forecast |
| + / − | Light brightness ±10%, thermostat one step, media player volume ±5% |
| D-pad | Move the selection without the sensor bar |
| 1 | Load the dashboard again and check for an update |
| 2 | Save a screenshot as `screenshot-<n>.bmp` next to `boot.dol` |
| HOME | Back to the Homebrew Channel |

The music menu shows your `favorites:` and the speaker's own radio stations, with play/pause and a volume bar. The climate menu shows the target temperature on a dial with − and +, the current temperature and humidity, and buttons for the thermostat's HVAC modes and presets. B or HOME closes either menu.

The forecast shows the next 8 hours with rain bars and a card for each of the next 7 days. A, B or HOME closes it.

![The forecast screen, with a made-up forecast](docs/forecast.png)

## What you need

- A Wii with the [Homebrew Channel](https://wii.hacks.guide/) and network access.
- A USB drive or SD card (FAT32).
- Home Assistant reachable over plain HTTP on the LAN, by IP address.
- Docker, to build. No local toolchain is needed.

## 1. Build

```sh
./build.sh                          # writes boot.dol and boot.version
```

The first run builds a Docker image with devkitPPC and nightly Rust ([docker/Dockerfile](docker/Dockerfile)) and takes a few minutes; after that a build takes seconds.

To see a layout without the Wii, render it on your own machine. It uses the Wii's drawing code with made-up states and the demo agenda:

```sh
cargo run -p preview -- dashboard.yaml preview.bmp
cargo run -p preview -- --weather    # with the forecast screen open
```

The screenshots above are made this way.

## 2. Create a token

In Home Assistant, open your profile → **Security** → **Long-lived access tokens** → **Create token**. A token of a non-admin user is enough. It is safest to create a separate user for the Wii.

## 3. Configure the connection

```sh
cp config.example.ini config.ini
```

| Key | What |
|---|---|
| `host` | Home Assistant's IP address on the LAN. No `.local` names, no HTTPS |
| `port` | Usually `8123` |
| `token` | The token from step 2 |
| `dashboard` | Where the screen layout is, normally `/local/wii-dashboard.yaml` |
| `update` | Where updates are published, normally `/local/wii-dashboard`. Leave empty to turn updates off |
| `timezone` | Optional POSIX TZ rule. Empty means Home Assistant's own time zone |

`config.ini` is read from the drive only and is never built into `boot.dol`, because published updates are readable by anyone on the network.

## 4. Describe the screen

The layout lives on Home Assistant, so you change it without touching the Wii. Edit [dashboard.yaml](dashboard.yaml) (every key is commented) and copy it over:

```sh
scp dashboard.yaml root@<ha>:/config/www/wii-dashboard.yaml
```

| Key | What |
|---|---|
| `title`, `columns` (2–5), `refresh` (seconds) | The header, the grid and how often states are read |
| `weather` | `entity`, plus optional `max` (today's high) and `rain` (when rain starts) sensors |
| `tiles` | One per tile: `entity` (or a list switched together), `name`, `span` in columns; `agenda: true` for the agenda |
| `agenda` | `days`, `calendars` (`entity` and `color` as `RRGGBB`), `demo: true` for made-up events |
| `favorites` | Music menu items: `name`, `uri`, and `type` (default `playlist`) |

Tiles understand `light`, `switch`, `fan`, `input_boolean`, `automation`, `lock`, `siren`, `cover`, `climate`, `media_player`, and `scene`, `script`, `button`, `input_button` (pressed with A). Any other entity shows its state. A `sensor` after a thermostat shows as its humidity.

`/local/` needs no login, so anyone on the LAN can read this file: put entity ids in it, never secrets. After an edit, press 1 on the Wii. A mistake shows an error with the line number, and A tries again.

## 5. Install on the Wii

Copy these files to `apps/ha-dashboard/` on the USB drive or SD card:

```
apps/ha-dashboard/
├── boot.dol
├── meta.xml
└── config.ini
```

Then start **HA Dashboard** from the Homebrew Channel.

For a quick test without the drive, open the Homebrew Channel and send the build over the network:

```sh
./wiiload.py <wii-ip> boot.dol
```

It still needs `config.ini` on the drive.

## 6. Optional: a channel in the Wii menu

This adds a channel that starts `apps/ha-dashboard/boot.dol` from USB (or SD) straight from the Wii menu, with its own banner:

```sh
./build.sh forwarder
cd channel
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
.venv/bin/python make_wad.py        # writes ha-dashboard.wad
```

Install `ha-dashboard.wad` with a WAD manager. The channel runs on IOS58, the same IOS as the Homebrew Channel. To start it at power-on, use Priiloader's autoboot.

## 7. Optional: over-the-air updates

```sh
./build.sh && ./publish.sh          # to root@<host from config.ini>:/config/www/
```

`publish.sh` uses scp to the Home Assistant SSH add-on; pass `user@host` as its first argument to use another host. With `update=` set in `config.ini`, the Wii checks for a newer build at start-up and when you press 1. A newer build is:

1. checked against its published size and SHA-256,
2. written next to `boot.dol` and read back,
3. swapped in, with the old build kept as `boot-prev.dol`,
4. started by relaunching the channel.

If an update ever breaks, rename `boot-prev.dol` back to `boot.dol`.

## Troubleshooting

| Screen says | Do |
|---|---|
| No SD card or USB drive with apps/ha-dashboard/config.ini | Check the folder name and that the drive is FAT32 |
| cannot resolve host / cannot connect | `host` must be an IP address and `port` HA's plain HTTP port |
| token rejected (401) | The token is wrong or was revoked |
| time zone unknown, set timezone= | Add a POSIX rule to `config.ini`, e.g. `timezone=CET-1CEST,M3.5.0,M10.5.0/3` |
| HTTP 404 on the dashboard | `wii-dashboard.yaml` is not in `/config/www/`, or HA has not served `/local/` yet: restart HA once after creating `www/` |
| dashboard line N: … | Fix that line in the YAML and press A |
| polling every 5s, with an amber dot | The websocket is down; states still update by polling. It tries again every 10 seconds |

The dot bottom right shows the connection: blue means live over the websocket, amber means polling, `!` means Home Assistant cannot be reached.

## How it works

- `core/` holds everything that does not touch the hardware (config and YAML parsing, layout, JSON, agenda, time zones, update checks, the websocket protocol) and is tested on the host with `cargo test -p dashboard-core`.
- States come in live over Home Assistant's websocket (`/api/websocket`, `subscribe_entities` on the dashboard's entities only), so a change shows within a second. A full fetch over HTTP still runs every 2 minutes as a safety net. When the websocket is down, the dashboard polls `GET /api/states/<entity>` every `refresh` seconds instead.
- The agenda comes from `calendar.get_events` every 5 minutes. The forecast comes from `weather.get_forecasts` (hourly and daily) only while its screen is open, and is kept for 15 minutes; the weather entity must support both. Buttons are `POST /api/services/...` calls. The network runs in two threads of its own, so the picture never stalls.
- The time comes from Home Assistant, not from the Wii: UTC from the `Date` header of every answer, the time zone from `/api/config`.
- The channel's forwarder jumps to `boot.dol` without reloading IOS, so the dashboard reloads IOS itself first; otherwise it cannot open the USB drive again.
- Text is Comfortaa (SIL OFL, see [fonts/](fonts/)), rendered with [fontdue](https://github.com/mooman219/fontdue).
