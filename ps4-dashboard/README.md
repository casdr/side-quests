# PS4 dashboard

Home Assistant on the TV through a jailbroken PS4 (GoldHEN), laid out like the console's home screen: lights, speakers, thermostats and curtains per room, with the weather, an agenda and a doorbell overlay. Written in C on the OpenOrbis toolchain, drawing a 1920x1080 frame in software. States arrive live over Home Assistant's websocket.

![A walk through the screens, with made-up data](docs/tour.gif)

- The bar at the top holds the weather, the categories (Lights, Music, Climate, Covers), the agenda and reload.
- Below the bar is a row of rooms for the chosen category. The selected room is large, with a summary beside it ("3 of 4 on", "Playing").
- Under the row are that room's devices and the buttons for the chosen device.
- The background takes the colour of the category. When music is playing, it shows a blurred copy of the album cover instead.

| DualShock 4 | Does |
|---|---|
| ← → | Move along the rooms, devices or buttons |
| ✕ | On a room: switch the whole room (lights on/off, covers open/close). On a button: press it |
| ↓ | To the room's devices, then to the chosen device's buttons |
| ↑ | Back up, then to the top bar |
| ○ | Back. On the room row: start the screensaver |
| L2 / R2 | Previous / next category, from anywhere |
| L1 / R1 | Light brightness ±10%, thermostat one step, speaker volume ±5% |
| △ | Load the dashboard YAML again |
| Options | Frame timing and connection overlay |

## The screens

**Rooms.** Each category shows its rooms. ✕ on a room switches all of it; ↓ goes to a single device and its buttons.

![The lights in the living room](docs/home.png)

**Music.** Play/pause, previous, next, volume, shuffle and repeat (off → all → one). Pills add the other speakers to this one's group or take them out. Your `favorites:` and the speaker's own radio stations are listed too. The card on the right shows the album cover, volume and progress.

![A speaker playing](docs/music.png)

**Agenda.** From the bar: four days at a time, with start and end times. ← → move one day, L1 / R1 move four.

![The agenda, with made-up events](docs/agenda.png)

**Weather.** From the weather in the bar: the next 12 hours with rain bars, and a card for each of the next 7 days.

![The forecast, made up](docs/weather.png)

**Doorbell.** When a trigger entity changes, the camera and its actions show over everything. With a `stream:` (a go2rtc MJPEG URL) the camera is live; until the first frame it shows a snapshot every 2 s. ↑ ↓ choose, ✕ runs, ○ dismisses. It closes after `timeout` seconds, or 8 s after an action.

![The doorbell overlay, with a placeholder camera picture](docs/doorbell.png)

**Screensaver.** After `screensaver` seconds without a button, or on ○ from the room row: a dark screen with a drifting clock, the weather and what's playing. The button that wakes it does nothing else.

All screenshots come from the Mac build against a made-up Home Assistant ([dev/mock-ha.py](dev/mock-ha.py)), so none of it is real.

## What you need

- A PS4 with [GoldHEN](https://github.com/GoldHEN/GoldHEN) and network access.
- Home Assistant reachable over plain HTTP on the LAN, by IP address.
- Docker, to build. No local toolchain is needed.
- Optional: [go2rtc](https://github.com/AlexxIT/go2rtc) for a live doorbell camera.

## 1. Create a token

In Home Assistant, open your profile → **Security** → **Long-lived access tokens** → **Create token**. A token of a non-admin user is enough. It is safest to create a separate user for the PS4.

## 2. Configure the connection

```sh
cp config.example.ini config.ini
```

| Key | What |
|---|---|
| `host` | Home Assistant's IP address on the LAN. No `.local` names, no HTTPS |
| `port` | Usually `8123` |
| `token` | The token from step 1 |
| `dashboard` | Where the screen layout is, normally `/local/ps4-dashboard.yaml` |
| `stream_user`, `stream_password` | Optional: the login for the doorbell's camera stream |
| `timezone` | Optional POSIX TZ rule. Empty means Home Assistant's own time zone |

`config.ini` is built into the package. That makes the `.pkg` contain your token, so both stay out of git. To change the connection without rebuilding, put a `config.ini` in `/data/ha-dashboard/` on the PS4 (over FTP). It wins over the built-in one.

## 3. Describe the screen

The layout lives on Home Assistant, so you change it without rebuilding. Edit [dashboard.yaml](dashboard.yaml) (every key is commented) and copy it over:

```sh
scp dashboard.yaml root@<ha>:/config/www/ps4-dashboard.yaml
```

| Key | What |
|---|---|
| `refresh`, `screensaver` | Seconds between full refreshes, and seconds without a button before the screensaver (0: never) |
| `weather` | `entity`, plus optional `max` (today's high) and `rain` (when rain starts) sensors |
| `categories` | Each with a `name` and `rooms`; each room with a `name` and `devices` (`entity`, or a list switched as one, and `name`). The type (lights, music, climate, covers) is worked out from the first device |
| `agenda` | `days`, `calendars` (`entity` and `color` as `RRGGBB`), `demo: true` for made-up events |
| `favorites` | Music buttons: `name`, `uri`, and `type` (default `playlist`) |
| `doorbell` | `timeout`, and `triggers`: an `event` entity, `title`, `camera`, optional `stream`, and `actions` (`label`, `action`, `entity_id`) |

A `sensor` after a thermostat shows as its humidity. `/local/` needs no login, so anyone on the LAN can read this file: put entity ids in it, never secrets. After an edit, press △. The same file is built into the package and used when Home Assistant doesn't have one.

## 4. Build

```sh
./build.sh                          # writes IV0000-HASS00001_00-HADASHBOARD00000.pkg
```

The first run builds the Docker image from [docker/Dockerfile](docker/Dockerfile): OpenOrbis v0.5.4 with clang 18, pinned by checksum. That takes a few minutes; after that a build takes seconds.

## 5. Install on the PS4

1. Copy the `.pkg` to the PS4: on a USB stick (exFAT or FAT32), or with GoldHEN's FTP server: `curl -T <pkg> ftp://<ps4>:2121/data/pkg/`.
2. Install it with GoldHEN's package installer (Debug Settings → Game → Package Installer).
3. Start **Home Assistant** from the home screen.

## Try it on the Mac

The same code runs on the Mac with SDL2 (`brew install sdl2 freetype`):

```sh
make mac && build/mac/ha-dashboard              # against your Home Assistant, from config.ini
```

Without a Home Assistant, run it against the made-up one. It makes up a state for every entity in `dashboard.yaml`, plus a forecast, an agenda and coloured squares for album covers and camera pictures. Lights, covers and play/pause respond to the buttons.

```sh
python3 dev/mock-ha.py &
HA_CONFIG=dev/demo.ini build/mac/ha-dashboard
```

| Key | Button |
|---|---|
| Arrow keys | D-pad |
| Enter | ✕ |
| Esc | ○ |
| T | △ |
| Q / E | L1 / R1 |
| Z / C | L2 / R2 |
| Tab | Options |

For screenshots, `--script` presses buttons by itself: `L R U D` for the d-pad, `X O T P` for ✕ ○ △ Options, `1 2 3 4` for L1 R1 L2 R2, and `W` waits a moment. Then:

- `--screenshot out.bmp` saves the frame once the script has run.
- `--record out.gif` records it all as a GIF (needs `ffmpeg`).

```sh
HA_CONFIG=dev/demo.ini build/mac/ha-dashboard --screenshot music.bmp --script WWW4WWW
```

| Variable | Does |
|---|---|
| `HA_CONFIG=<file>` | Reads this `config.ini` instead |
| `HA_FAKE_BELL=1` | Shows the first doorbell overlay without a real ring |
| `HA_SCREENSAVER=<s>` | Overrides the screensaver delay |
| `HA_PROFILE=1` | Logs frame timing |

`make icon` redraws `sce_sys/icon0.png`.

## Troubleshooting

| Screen says | Do |
|---|---|
| /data/ha-dashboard/config.ini not found | Build with a `config.ini`, or put one in `/data/ha-dashboard/` |
| cannot resolve host / cannot connect | `host` must be an IP address and `port` HA's plain HTTP port |
| token rejected (401) | The token is wrong or was revoked |
| time zone unknown, set timezone= | Add a POSIX rule to `config.ini`, e.g. `timezone=CET-1CEST,M3.5.0,M10.5.0/3` |
| the built-in dashboard: … / line N: … | Fix that line in the YAML on Home Assistant and press ✕ |
| An amber dot by the clock | The websocket is down; states still update by polling every 5 seconds |

The dot beside the clock shows the connection: green means live over the websocket, amber means polling, red means Home Assistant can't be reached.

## How it works

- **Live states:** [ws.c](source/ws.c) logs in over Home Assistant's websocket, runs `subscribe_entities`, merges the compressed state changes, pings every 30 s and reconnects with back-off. A full refresh over HTTP still runs every `refresh` seconds.
- **HTTP:** [ha.c](source/ha.c) does the actions, album covers, snapshots, the agenda (`calendar.get_events`) and the forecast (`weather.get_forecasts`, fetched only while the screen is open). It keeps the clock in step with Home Assistant's `Date` header and time zone.
- **Configuration:** [config.c](source/config.c) reads `config.ini` and the entities, agenda and favourites from the YAML, with [yaml.c](source/yaml.c) as a small YAML reader. [dash.c](source/dash.c) reads the categories, rooms and doorbell triggers.
- **Drawing:** [gfx.c](source/gfx.c) draws into a 1920x1080 ARGB frame in software. Each frame is recorded as a list of commands and drawn in 6 horizontal bands on parallel threads: anti-aliased rounded rectangles, circles and lines, bilinear images, and FreeType text with a glyph cache. On the PS4, FreeType is the system's (`libSceFreeType`).
- **Platforms:** [platform_ps4.c](source/platform_ps4.c) uses the PS4's own video out and pad; [platform_sdl.c](source/platform_sdl.c) is the Mac's SDL2 window. On both, the d-pad and the left stick repeat while held.
- **Screens:** [main.c](source/main.c) holds the worker threads (actions, refresh, agenda, album covers, camera, forecast), the screens and their animations.
- **Fonts and images:** text is [Inter](https://rsms.me/inter/) (SIL OFL), close to the console's own typeface. Icons are [Material Design Icons](https://pictogrammers.com/library/mdi/), the same set Home Assistant uses. Album covers and camera snapshots are decoded with [stb_image](https://github.com/nothings/stb) (public domain, JPEG and PNG only).
