# Cortana: where things stand

Updated Dec 31, 2026. Everything is on the `cortana` branch; `main` doesn't have Cortana yet. How it all works is in [CORTANA.md](CORTANA.md).

## Continue on the home PC

1. Get the project:
   ```powershell
   git clone -b cortana https://github.com/iitugii/tdeck.git
   ```
   If it's already there: `git fetch`, `git switch cortana`, `git pull`.
2. Copy two files from the laptop to the same places, by USB stick or your own network. They hold keys, so never send them through GitHub:
   - `src\cortana\cortana_secrets.h`
   - `tools\cortana_bridge\.env`

   Without them, setup makes a new key and settings. That also works, because the T-Deck gets flashed in step 5 anyway. Any WireGuard settings would need entering again.
3. Close Cortana on the laptop.
4. Double-click `tools\cortana_bridge\Setup Cortana.bat`. On a 16 GB card it picks `gemma4:12b` and runs Whisper `large-v3-turbo` on the GPU, about 10 GB of downloads. Choose Yes when Windows asks about the firewall.
5. Flash the T-Deck, because it still points at the laptop. That needs PlatformIO (once) and the USB cable:
   ```powershell
   python -m venv .venv
   .\.venv\Scripts\pip.exe install platformio==6.2.0
   .\.venv\Scripts\pio.exe run -e tdeck_plus -t upload
   ```
6. Say "Cortana, what time is it?" After that, start her with `start_bridge.bat`.

## Works

| Part | Checked on |
|---|---|
| "Cortana, ..." hands-free, answers out loud | Real T-Deck and laptop |
| Hearing her name in the owner's voice | Real T-Deck; 45 of 45 test clips on the laptop's speech model, 8 of 9 on the home PC's |
| Radio style: "Copy that", "Negative", no closing questions | Laptop's AI model (`qwen3.5:4b`), 58 of 63 replies good |
| One-click setup | Laptop (Windows, RTX 2080 Max-Q 8 GB) |
| Weather from the dashboard | Laptop's AI model, 49 of 52 answers right; T-Deck part only simulated and built |

## Not checked yet

- Weather on the real T-Deck. Open the Weather screen once so there's a forecast, then ask "Will it rain tomorrow?"
- The home PC: setup there, and the radio style on `gemma4:12b`. The wording was tuned for the laptop's small model, so it may need a change (`SYSTEM_PROMPT` in `cortana_bridge.py`).
- Battery life with Hands-free on, and `wake word uses N% of one core` in the serial monitor. At 90% Hands-free turns itself off.
- Away from home through the WireGuard tunnel. The PC's firewall also needs a rule for the tunnel's subnet (CORTANA.md, section 3).

## Known limits

- She can't control anything yet: no lights, locks, timers, calls or messages. She says "Negative" to those on purpose. Without that wording, the small model claimed the front door was locked.
- She sometimes forgets what you told her a moment ago ("Where did I park?"). A bigger model should do better.
- She uses the PC's clock, so on a trip she gives home time.
- After a trip, the weather needs a new GPS fix to be right for the new place.
- The PC has to be awake. If its address changes, run setup again. A fixed address in the router avoids that.

## If something goes wrong

- **She plays your voice back instead of answering:** `temp_catcher.py`, an early stand-in on the laptop, is running. Run setup and let it close it.
- **Nothing happens:** check the dot by the clock (Hands-free is on), then the bridge window. `false trigger ignored` means she didn't recognize her name. No new line means the T-Deck can't reach the PC, often a firewall. Norton has its own.
- **Setup stops:** it says why, and saves a report without keys in `dist-private\cortana_setup_report.txt`.

## Next ideas

1. Start her with Windows (Task Scheduler).
2. Let her do things, starting with Home Assistant, so "Turn on the lights" works.
3. Start speaking before the whole answer is ready.
4. Merge `cortana` into `main`. Until then, `main` doesn't ignore the key files, so don't run `git add .` there.

## Tests

```powershell
tools\cortana_bridge\.venv\Scripts\python.exe -m pip install pytest
tools\cortana_bridge\.venv\Scripts\python.exe -m pytest tools\cortana_bridge\tests
```

61 pass. They don't need a T-Deck, Ollama or a key.
