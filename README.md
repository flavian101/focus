# Focus

A native Windows (C++20) app that helps you **focus**, notice how you **feel**, and keep your
**AI use deliberate** instead of automatic.

Each session is a small contract with yourself:

1. Say *what* you will get done, *what you will try on your own first*, and *what you plan for
   AI*: **Solo** (none), **AI when stuck** (on your own first, within a budget; the default) or
   **AI throughout** (AI is how this session works).
2. Do a 10-second mood/energy check-in.
3. Work. Focus watches which kind of window is in front (editor, distraction, AI assistant),
   counts AI visits against your plan, and nudges you with a notification when you go over: a
   solo session warns on the first visit, a budgeted one when the budget is used up, and an
   AI-throughout session records visits without nagging.
   Time with no keyboard/mouse input for 5 minutes is counted as "away", not focus, and
   Eye Care (every 20 min) and Stretch (45 min) reminders pop up while you work. Water and meals are
   handled all day by the Qt app (see below).
4. Check in again. Everything is saved locally, and `focus stats` shows trends.

Everything stays on your machine (`%LOCALAPPDATA%\Focus\focus.db`). Window titles are used to
decide a category and are then discarded, except at the highest tracking level, which also keeps the
titles of pages you spend a minute or more on (for 30 days by default). What is stored is category
totals, app names and page titles (depending on the tracking level) and plain numbers about how the
keyboard and mouse were used.

## Build (Windows)

Requirements: Visual Studio 2026 (Desktop development with C++) and **CMake 4.2 or newer**
(the first version that knows the "Visual Studio 18 2026" generator; check with `cmake --version`).

```
cmake --preset vs2026
cmake --build --preset vs2026-debug
ctest --preset vs2026-debug
build\vs2026\src\app\Debug\focus.exe start
```

On Visual Studio 2022, use the `vs2022` presets instead. If your CMake is older than 4.2, either
install a newer one from cmake.org or use the `ninja` preset from an
"x64 Native Tools" developer prompt.

If your network blocks sqlite.org, install SQLite another way (e.g. vcpkg) and configure with
`-DFOCUS_FETCH_SQLITE=OFF`.

## The Qt window (optional)

`focus_ui` is a Qt Quick front end. It uses the same database as the console app.

- **Today**: plan your day. Add tasks with a priority (Must / Should / Could) and a time estimate;
  you get at most 3 Musts, because if everything is a must, nothing is. Tick tasks off, drop them,
  or press Focus to start a session on one: its time is added to the task, and the check-in offers
  to mark it done. Each task also carries a plan for AI (click the chip to cycle solo, AI when
  stuck, AI throughout) that its sessions start from, and shows how much of its time went to AI.
  Unfinished tasks from earlier days can be carried over in one click.
- **Health**: water and meals, all day while Focus runs in the tray (even with the window closed).
  Water is a *pace*, not a timer: pick a daily goal and you are nudged only when you fall behind the
  pace for your waking day, never right after logging a glass. Meals use windows (breakfast, lunch,
  dinner): you are reminded when a window opens and every 30 minutes until you tap "I ate" or "Skip".
  Reminders are held back while you are away from the keyboard and appear when you return.
  The tray menu has "Log a glass of water".
- **Activity**: what your computer day looked like. While Focus runs in the tray it records, minute
  by minute, which *category* (focus / AI / other / distraction / away) and which *app name* was in
  front. You see an hour-by-hour stacked chart, your most used apps, your longest focus block, and how
  often you switch apps. Time away from the keyboard is counted as away, and time the laptop slept
  is not counted at all. **Hands-on focus** is the share of your focus time that had real keyboard or
  mouse input, which tells "the editor was open" apart from "I was working in it"; it also notes how
  often the window or tab changed. **Privacy:** what is stored, on this computer, is app names,
  categories and numbers: seconds with input, how often the window changed and, in the highest
  level only, how many scrolls, key presses and clicks and the titles of pages you spend a minute or
  more on. Never *which* keys, never what you type (the counters decide from the kind of event alone
  and do not read the key or the pointer position). Titles are only kept at the highest level, for the
  number of days you choose, and never for private browser windows, password managers or apps you
  exclude. You can pause tracking or delete today's data (titles included) from the same page.
  Under the cards, a line appears when a stretch of the day looked like **doom-scrolling** (steady
  scrolling with almost no typing, measured against how much *you* scroll while working) or like
  **hopping between windows**. It is a signal to look at, not a verdict.
- **Settings** (top right): pick an accent colour and theme, write a few words about you and what this
  computer is for, and choose how much detail tracking keeps. *Work hours* (days and times you set) and
  *outside work hours* each have a mode: **Full + counts** is Full detail plus the scroll, key and
  click counts (the only level that listens for them at all; nothing is installed in any other level),
  **Full detail** keeps the app name (code, chrome), **Category only** keeps just "40 minutes of
  distraction" and never which app, **Off** records nothing. The default is full detail during work
  and category only outside it. The tray icon's tooltip shows the
  mode that is active right now.
- On the Activity tab you can **click an app to correct its category** ("this app is Focus"). The
  correction applies from then on and re-labels today's recorded time. For a browser it only changes
  the default, so an AI chat or a video feed in a tab is still recognised. At the highest level,
  opening an app also lists its **pages**, and you can correct a single page ("this lecture is
  Focus"), which wins over the guess: its time moves in the page list and in the day's totals, and
  the next time you open that page it is labelled that way. That is how a video with "Claude" in its
  title stops counting as an AI tool.
- **Suggestions from a local model.** The app is built to work with a language model that runs on
  your own computer (none is included and none is ever downloaded: until you point Settings at a
  model file, nothing is asked and nothing is suggested; see "A local model" below). Every couple of minutes, never during a focus session, it is asked about a
  few pages that had at least two minutes of your time and that you have not labelled. It sees the
  page's title, a few numbers (minutes, how much of the time you were typing or clicking, scrolls,
  visits) and what you wrote about yourself in Settings, never what was on the page, and nothing
  leaves the machine. It can only **suggest**: a page where it is at least fairly sure and
  disagrees with the current label shows "Suggested: Focus" with Accept and Ignore. Accept is
  exactly choosing that label yourself; Ignore is final. A page it agrees with, or could not tell
  about, is remembered and not asked about again until a different model is installed. Suggestions
  contain page titles, so they are deleted with the day, the retention period and an excluded app,
  like the titles themselves.
- **Insights**: animated summary cards and a weekly chart, with recent sessions and AI use. The AI
  cards show how long you work on your own before asking (and how often that was long enough), how
  often AI helped, and a one-line read of the week: solo sessions that used AI, back-to-back
  asking, reaching for AI early, visits that mostly did not help.
- **AI visits** are kept one by one: when each began, how long it lasted, and whether it helped.
  After a visit a one-tap "Did that help?" appears; it is optional, and an unanswered one means
  *unknown*, never "bad". Only when and for how long are kept, never what was asked or answered.
  Sessions recorded before this existed have no visit history and are shown as unknown, not guessed.
- A live session screen with a progress ring and an AI tracker that follows the plan, a check-in
  sheet, a tray icon, and light/dark themes with a choice of accent colours.

1. Install Qt 6 with the Qt Online Installer and tick **Qt 6.x > MSVC 2022 64-bit**
   (that kit works with Visual Studio 2026).
2. Build with the UI switched on, pointing CMake at your Qt kit (adjust the version and path):

```
cmake --preset vs2026 -DFOCUS_BUILD_UI=ON -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/msvc2022_64
cmake --build --preset vs2026-release
build\vs2026\src\ui\Release\focus_ui.exe
```

The build runs `windeployqt` so the exe starts without Qt on your PATH. `ctest --preset vs2026-debug`
also runs `ui_self_test`, which loads the real QML, plays through a session and writes screenshots to
`build\vs2026\ui-screenshots`.

If a rebuild fails with `LNK1104: cannot open file '...focus_ui.exe'`, the app is still running
(closing its window keeps it in the tray so a session is not lost). Quit it from the tray icon,
or run `Get-Process focus_ui | Stop-Process`, then build again.

## A local model (optional)

The suggestions above need a language model running on your machine. It is off by default and
nothing is fetched unless you ask: Focus never downloads a model, you choose a `.gguf` file you
already have.

1. Build with the engine: `cmake --preset vs2026 -DFOCUS_WITH_LLAMA=ON`. llama.cpp is a git
   submodule in `extern/llama.cpp` (no network code is built into it), and configure fetches it
   for you the first time; by hand that is `git submodule update --init --depth 1`. For a GPU,
   add `-DGGML_VULKAN=ON` (any GPU, needs the Vulkan SDK) or `-DGGML_CUDA=ON` (NVIDIA, needs the
   CUDA toolkit). To build your own llama.cpp checkout instead, add `-DFOCUS_LLAMA_DIR=<path>`.
2. In Settings, under the model line, press **Browse** and pick the file. A small instruct model
   (roughly 1-4 billion parameters, 4-bit) is plenty: the model only ever answers one label.
3. Choose how it is kept. **Load when needed** reads it the first time a page is reviewed and
   frees the memory after 2 minutes to an hour unused. **Keep loaded** holds it until you quit.
   **CPU (RAM)** keeps the weights in memory and computes on the processor; **GPU (VRAM)** puts the
   layers on the graphics card, if the build has a GPU backend (otherwise it quietly uses the CPU).

The answer is forced into one of the allowed labels, and the page title is handed over as plain
text, so a hostile title cannot rewrite the instructions. To try a model without the app, run the
tests with `FOCUS_TEST_MODEL=<path to the .gguf>`. Moving the llama.cpp version (the commit the
submodule points at; see `git submodule status`) means re-reading its `llama.h`, because its C API
changes often, and re-running that test.

## Run the console app

Visual Studio: set `focus.exe` as the startup item and press F5. With no arguments it asks for
your goal interactively (same as `focus start`).

PowerShell does not run programs from the current folder by name, so from the build folder use
`.\focus.exe start`. To run `focus` from anywhere, install it and put it on your PATH:

```
cmake --install build\vs2026 --config Release --prefix "$env:LOCALAPPDATA\Programs\Focus"
[Environment]::SetEnvironmentVariable("Path", $env:Path + ";$env:LOCALAPPDATA\Programs\Focus\bin", "User")
```

Open a new terminal afterwards, then `focus start` works anywhere.

## Use

```
focus start [--goal TEXT] [--approach TEXT] [--minutes N] [--ai-budget N|none] [--no-reminders]
focus stats [--days N]
```

| Hotkey (global) | Action |
| --- | --- |
| Ctrl+Alt+P | pause / resume |
| Ctrl+Alt+A | log an AI use Focus can't see (e.g. AI inside your editor) |
| Ctrl+Alt+Q | abandon the session (it is still saved) |

## Layout

```
src/
  core/      Timer, SessionManager, CheckIn, Statistics, Configuration   (portable, no Win32)
  services/  ActivityClassifier (AI awareness)                           (portable)
  llm/       the local model: ModelFactory, LlamaModel (-DFOCUS_WITH_LLAMA)
  storage/   SQLite wrapper, migrations, repositories                    (portable)
  platform/  window detection, tray + notifications, hotkeys, paths      (Win32 only)
  app/       main, Application (message loop), console prompts, reports
tests/       doctest unit tests for everything portable
```

Rule of thumb: dependencies point downward. `core` knows nothing about SQLite or Win32,
which is why it can be unit-tested without a clock, a window, or a database.

## Roadmap

- Editable meal times and waking hours (a settings page)
- A daily review built on the activity data, then an optional local-model summary
- Global hotkeys in the Qt window (the tray menu covers them for now), a settings page, custom icon
- Break flow after a session (short/long breaks) on top of the Scheduler
- Achievements, and reminders that run all day (needs a background mode)
- Storage/Preferences: user-editable rules and defaults
- Weekly review: "what was I doing when my mood dropped?"
