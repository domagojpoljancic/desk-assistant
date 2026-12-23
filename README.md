<p align="center">
  <a href="docs/demo.mp4"><img src="docs/demo.gif" width="480" alt="Animated tour of the desk display: it turns from its back to the front, then shows spending, sessions, calendar, news, football, weather, calls and a focus clock"></a>
</p>

<h1 align="center">Desk display</h1>

<p align="center">
  A small touch screen for your desk that shows what you would otherwise keep checking:<br>
  your next meeting, your Claude sessions, whether your mic is on, the news, the weather and the football.
</p>

<p align="center">
  <a href="docs/demo.mp4">Watch in full quality</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#set-it-up-with-ai">Set it up with AI</a> ·
  <a href="#how-it-works">How it works</a>
</p>

<p align="center"><sub>The demo uses invented meetings, sessions, spending and weather.</sub></p>

## What it does

| | | |
|:---:|:---:|:---:|
| <img src="docs/calendar.png" width="240" alt="Calendar page"><br>**Calendar**<br>Counts down to your next meeting | <img src="docs/call.png" width="240" alt="Call screen"><br>**In a call**<br>Mic, camera, sharing and call time in Teams | <img src="docs/sessions.png" width="240" alt="Claude sessions page"><br>**Claude sessions**<br>Which chats work, wait for you or are done |
| <img src="docs/claude.png" width="240" alt="Claude spending page"><br>**Claude spending**<br>This month against your limit, with a forecast | <img src="docs/news.png" width="240" alt="News page"><br>**News**<br>Your feeds, a daily AI summary, and one tap to send a story to your phone | <img src="docs/football.png" width="240" alt="Football page"><br>**Football**<br>Games and tables of up to four leagues, plus your club |
| <img src="docs/weather.png" width="240" alt="Weather page"><br>**Weather**<br>Several cities, opened from the temperature button | <img src="docs/radar.png" width="240" alt="Rain radar"><br>**Rain radar**<br>Rain on the map around your city | <img src="docs/clock.png" width="240" alt="Focus clock"><br>**Focus clock**<br>One tap on the moon hides everything else |

Pages change by themselves. Swipe to change them yourself, or pin one with the pin button. The screen can go dark at night and when your Mac is away.

## What you need

- **The display:** [Waveshare ESP32-S3-Touch-LCD-4](https://www.waveshare.com/esp32-s3-touch-lcd-4.htm), **Rev 4.0** (printed on the back). Other revisions are wired differently and are not supported.
- **A USB-C cable** that carries data, and a 2.4 GHz Wi-Fi.
- **A computer** to install it once. These steps are for a Mac.

Not every page needs the same things:

| Page | Works on its own | Needs a Mac that is on |
| --- | :---: | --- |
| News, football, weather, radar, clock | ✅ | |
| Full article texts | | ✅ |
| Daily AI summary | | ✅ with [Claude Code](https://claude.com/claude-code) |
| Claude spending and sessions | | ✅ with Claude Code |
| Calendar | | ✅ with Claude Code and its Microsoft 365 connection (Outlook) |
| Call screen | | ✅ with the Teams desktop app |

## Set it up with AI

The easiest way: open [Claude Code](https://claude.com/claude-code) or another coding assistant in an empty folder, connect the display by USB, and paste this:

```text
Help me set up the desk display from https://github.com/domagojpoljancic/desk-display
on my Waveshare ESP32-S3-Touch-LCD-4 (Rev 4.0). It is connected by USB.

1. Clone the repository and read README.md, the Makefile, dashboard/config.example.h,
   dashboard/settings.h and mac/config.example.json before you change anything.
2. Ask me to check that "Rev4.0" is printed on the back. Stop if it is another revision.
3. Check for arduino-cli, the esp32:esp32 core 3.3.12 and ArduinoJson 7. Tell me what is
   missing and ask before you install it. Then run "make setup".
4. Ask me, a few questions at a time: which pages I want and in which order, my time zone,
   my city, football leagues and club, which news topics I like, and when the screen should
   be dark. Suggest RSS feeds and check that each one really works.
5. Fill in dashboard/config.h, and mac/config.json if I want the Mac pages. If I don't use
   the Mac script, take claude, sessions and calendar out of PAGES.
6. Let me fill in dashboard/secrets.h myself. Never ask for my Wi-Fi password in the chat,
   don't read that file, and never commit it.
7. Run "make build" and "make upload", then check http://dashboard.local.
8. If I want the Mac pages, explain what mac/install.sh does, and run it when I agree.
9. Look at http://dashboard.local/screenshot.bmp for each page I chose and fix what is
   missing.

Explain things in plain language and tell me when I have to do something myself.
```

## Quick start

**1. Get the tools and the code**

```bash
brew install arduino-cli
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.12
arduino-cli lib install ArduinoJson@7.4.3
git clone https://github.com/domagojpoljancic/desk-display
cd desk-display
make setup     # Waveshare's libraries (about 260 MB) and your own copies of the settings files
```

**2. Fill in your settings**

These files stay on your computer; git ignores them. Nothing is preset: a page without its settings says so.

| File | What it holds |
| --- | --- |
| `dashboard/secrets.h` | Wi-Fi name and password, notification topic |
| `dashboard/config.h` | pages and their order, time zone, first city, football leagues, news feeds, night hours |
| `mac/config.json` | which parts of the Mac script run, Claude model, calendar hours, what the news summary should focus on |

A few examples for `dashboard/config.h`:

```cpp
const char TIMEZONE[] = "GMT0BST,M3.5.0/1,M10.5.0";
const char *const PAGES[] = { "news", "football" };          // without the Mac script
const Place HOME = { "London", "London, United Kingdom", 51.51, -0.13 };
constexpr League LEAGUES[] = {
  { "PREMIER LEAGUE", PREMIER_LEAGUE, "" },
};
```

**3. Install it on the display**

```bash
make build
make upload    # finds the display by itself; or: make upload PORT=/dev/cu.usbmodemXXXX
```

The display greets you with "Welcome" and is then reachable at `http://dashboard.local`.

**4. Add the Mac pages (optional)**

```bash
mac/install.sh
```

This starts a small script now and at every login. Run it again after changing `mac/config.json`; `mac/install.sh remove` stops it and takes it out of the login.

- **Claude pages and summary:** sign in to Claude Code with your own account. Open it once in `~/Library/Application Support/desk-agent` and trust that folder. The spending page reads the "Usage credits" line of `/usage`, so it stays empty on plans without one.
- **Calendar:** connect Microsoft 365 in Claude Code. `connector` in `mac/config.json` is the name Claude Code gives that connection.
- **Costs:** the calendar and the summary use a small amount of your Claude plan. Everything else is free.

**5. Send news to your phone (optional)**

Install the [ntfy](https://ntfy.sh) app and subscribe to the topic you put in `secrets.h`. Choose a long random name: anyone who knows it can read your notifications.

## How it works

```mermaid
flowchart LR
  subgraph net [Internet]
    F[RSS feeds] & W[Open-Meteo, RainViewer] & S[OpenLigaDB, Premier League]
    N[ntfy]
  end
  subgraph mac [Your Mac, optional]
    A[desk_agent.py] --- C[Claude Code]
    A --- T[Teams, macOS log]
  end
  D[Desk display<br>ESP32-S3]
  F & W & S --> D
  A -- HTTP on your Wi-Fi --> D
  D -- Send to me --> N --> P[Your phone]
```

- **The display** runs one Arduino program with [LVGL](https://lvgl.io). It fetches news, football and weather itself, and has a small web server for everything else.
- **The Mac script** is plain Python without extra packages. Each file in `mac/actions/` is one job with a `run(board, log)` function; add a file to add a job.

| Folder | What's in it |
| --- | --- |
| `dashboard/` | the program for the display; each page has its own `.h` file |
| `mac/` | the Mac script and its installer |
| `tools/` | makes club emblems and logos from pictures |
| `tests/` | checks the football data on a computer |
| `hello/`, `screentest/` | small programs to test a new board |

### Control it from anywhere on your network

| Request | What it does |
| --- | --- |
| `GET /` | status as JSON |
| `GET /screenshot.bmp` | a picture of the screen |
| `POST /show/<page>` | opens a page |
| `POST /pin?on=1` | keeps the current page (`on=0` to undo) |
| `POST /focus?on=1` | shows the focus clock |
| `POST /light?percent=5..100` | sets the brightness |
| `POST /night?from=hh:mm&to=hh:mm` | sets the hours it stays dark |
| `POST /weather?name=<city>, <country>` | adds a city (`DELETE` removes it) |

```bash
curl -X POST "http://dashboard.local/weather?name=Zagreb,%20Croatia"
```

## Good to know

- **Security:** the display has no password. Keep it on a network you trust and don't open it to the internet.
- **Power button:** a short press turns the screen off or on. Hold it for 3 seconds, until the ring is full, to turn the display off completely.
- **News feeds:** `site` in `dashboard/config.h` must match how the article links of that feed begin. Add the site to `article_sites` in `mac/config.json` to get full texts. The daily summary needs a `topic` there.
- **Club emblems:** they are trademarks, so they are not included. `make emblems` fetches small ones for your leagues, and `make logo IMG=~/Downloads/club.png` adds a large one for your club. Both stay on your computer. Build and upload again afterwards.
- **Teams and Claude sessions:** these read files and logs that Microsoft, Apple and Anthropic can change at any time, so an update may break them.

## If something doesn't work

| What you see | What to try |
| --- | --- |
| `make upload` finds no display | Use a USB-C cable that carries data. Or hold BOOT, press RESET, let go of BOOT, and try again |
| `dashboard.local` doesn't open | Check that your Wi-Fi is 2.4 GHz and your computer is on the same network. `make monitor` shows what the display is doing |
| A page says it isn't set up | Fill in its part of `dashboard/config.h`, then build and upload again |
| A Mac page stays empty | Look at `~/Library/Logs/desk-agent.log` |

## Licence

[MIT](LICENSE). This covers the code in this repository. `libraries/lv_conf.h` is an adjusted settings file from LVGL, also MIT, under its own copyright. Not covered: the Waveshare libraries, club emblems, or the Claude name and logo, which belong to their owners. This is a personal project, not connected to Anthropic, Microsoft or Waveshare.

Data comes from [Open-Meteo](https://open-meteo.com), [RainViewer](https://www.rainviewer.com), [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors, [OpenLigaDB](https://www.openligadb.de) and Fantasy Premier League.
