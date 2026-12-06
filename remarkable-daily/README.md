# Daily for reMarkable

A daily journal app for the reMarkable Paper Pro Move. Write your answers with the pen; Claude reads the handwriting and the day lands in a Notion daily note. Everything runs on the reMarkable itself, there is no server.

![The Today tab: last night's sleep, mood, energy and what I did, in handwriting](docs/screenshot.png)

## Why

I keep a daily note in Notion: how I feel, what I did, and the answer to a question I ask myself, a different deep one every day. I used to do this with a chatbot. But at the end of the day I'd rather sit down with a calm device than with a screen full of notifications, and a reMarkable is exactly that. So I made this app: I write the day by hand, and it still ends up in Notion.

## What's in a day

Each day has:

- **Sleep** from the Withings integration in Home Assistant: score, phases, heart rate, breathing.
- **Mood**: five faces to tap, with the time you tapped.
- **Energy**: 1 to 10.
- **Fields to write in**, spread over tabs, with your own questions. One field can answer a question of the day: picked at random from your own list, or thought up by Claude from your earlier notes.

The handwriting is kept on the device per day. With ‹ › you go back to earlier days, change what you wrote, and send it again: the app then replaces what it wrote in the note before, and leaves anything you added in Notion alone.

The note gets a section per tab and a heading per question, the answers as typed text, and the handwriting itself folded away under a toggle.

## What you need

- A reMarkable Paper Pro Move with [xovi](https://github.com/asivery/rm-xovi-extensions) and [AppLoad](https://github.com/asivery/rm-appload) 0.6 or newer, and SSH access as root. Tested on firmware 3.28.
- On your computer: Docker (the backend is built in a container), [uv](https://docs.astral.sh/uv/) (for `pyside6-rcc`), `ssh` and `python3`.
- A Notion database for the daily notes.
- A Claude API key from the [Claude Console](https://console.anthropic.com/). Reading a day's handwriting and thinking up a question costs a few cents.
- Optional, for sleep: Home Assistant with the Withings integration.

## 1. Set up Notion

1. Create an internal integration at [notion.so/profile/integrations](https://www.notion.so/profile/integrations) and copy its secret.
2. Share your daily notes database with it: open the database, **•••** → **Connections**, and add the integration. If the notes have a tag relation (like a **Tags** database with a **Daily Note** page), share that database too.
3. Copy the database's data source id: **•••** → **Copy data source ID** in the database's settings.

Notes are found and made by their title: `Daily note` followed by the date as a date mention, the way a "Daily note @Today" template makes them. If a day has no note yet, the app makes one when you open that day, with the same title, the calendar icon and the tag.

## 2. Fill in daily.json

```sh
cp daily.example.json daily.json
```

`daily.json` holds your keys. It is in `.gitignore`, and on the device only root can read it.

| Key | What |
|---|---|
| `anthropic_api_key` | Your Claude API key |
| `notion.token` | The integration's secret |
| `notion.data_source_id` | The daily notes database |
| `notion.title` | The first word(s) of a note's title, before the date. Default `Daily note` |
| `notion.title_property` | The database's title property. Default `Title` |
| `notion.tags_property`, `notion.tag` | A relation property and the title of the page it should point to, added to every note. Leave out for none |
| `home_assistant.url`, `home_assistant.token` | Home Assistant and a long-lived access token, for sleep |
| `sleep.sensor_prefix` | The start of the Withings sensors' entity ids, like `sensor.withings_` for `sensor.withings_sleep_score`. Leave `sleep` out to hide sleep |
| `language` | `en` or `nl`: the app, the note and what Claude is asked |
| `tabs` | The tabs of the app, which are the sections of the note |
| `fields` | What to write in, see below |
| `questions` | Questions for the field without a label, one picked at random per day. Empty: Claude thinks one up from your earlier notes |
| `mood`, `energy` | Show the faces and the energy buttons, on the first tab |
| `models.transcribe`, `models.question` | The Claude models for reading handwriting and for the question |

A field:

| Key | What |
|---|---|
| `id` | A stable id. The handwriting is saved under it, so don't change it once you use the field |
| `tab` | Which tab it is on |
| `label` | The question above it. `null`: the question of the day |
| `size` | Its share of the tab's height. Default 1 |
| `list` | Write the answer to Notion as a bulleted list, one item per line |

## 3. Deploy

Connect the reMarkable over USB or Wi-Fi, then:

```sh
./deploy.sh root@10.11.99.1
```

The address is optional: without it, the script uses `$REMARKABLE_HOST`, then `root@10.11.99.1` (USB). Daily shows up among the AppLoad apps.

After a deploy, close Daily with its **Close** button and open it again. AppLoad keeps the old app in memory until you do; swiping the app away only puts it in the background.

To check the keys and connections from the device:

```sh
ssh root@10.11.99.1 /home/root/xovi/exthome/appload/daily/backend/entry --today
```

## How it works

| Part | What |
|---|---|
| `ui/` | The QML app. Live ink is drawn as small rectangles (fast on e-ink) and painted into a canvas when the pen lifts |
| `backend/` | The AppLoad backend, a static Rust binary. It reads the pen from the kernel, keeps the days, and talks to Home Assistant, Notion and the Claude API |

The pen is read from `/dev/input` rather than through the system UI: that way no stroke start goes missing, and the app knows which end of the pen touches, so the back of the pen erases. Fingers don't write.

The days live on the device in `backend/state/days/<date>.json`: the strokes, mood, energy, sleep, and what Claude read. When you send a day, the backend draws the strokes to PNGs, has Claude read them, uploads them to Notion, and writes the note.
