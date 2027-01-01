# Cortana: where things stand

Updated Dec 31, 2026. Everything is on the `cortana` branch; `main` doesn't have Cortana yet. How it all works is in [CORTANA.md](CORTANA.md).

The home PC is set up and the T-Deck points at it. The steps below are for setting up another PC.

## Set up on another PC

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
| One-click setup | Laptop (RTX 2080 Max-Q 8 GB) and home PC (RTX 5080 16 GB), both Windows |
| Reminders and to-do list | 235 tests and a simulated T-Deck; the firmware builds |
| Wi-Fi: reconnects to saved networks by itself | Real T-Deck connects; 40 simulated situations, including a router that often doesn't answer |
| Wake word load | Real T-Deck: 22-24% of one core |
| Away from home through the WireGuard tunnel | Real T-Deck on a phone hotspot, UniFi gateway. The first answer took about 37 seconds. Needs the firewall rule for the tunnel's subnet (CORTANA.md, section 3) |
| Long-term memory (Hindsight), optional: answers from it, and "Remember that ..." saves to it | Home PC, typed questions; about 2 seconds an answer |
| Daily sales, clients and cash from a salon dashboard, optional | Home PC, typed questions. Read only, and the numbers never come from the AI model |
| Weather from the dashboard | Laptop's AI model, 49 of 52 answers right; T-Deck part only simulated and built |

## Not checked yet

- **Cortana reaching the home PC every time.** On Dec 31 she often said "Can't reach home PC". The T-Deck's Wi-Fi signal was very weak (-81 to -94 dBm), so this is probably the signal and not the PC. She now tries for 4.5 seconds instead of 0.6, and names the address that didn't answer.
- **Why the signal is weak.** Scan in Settings > Wi-Fi a few feet from the router. About -30 to -55 dBm there means the usual spot is too far away: add a 2.4 GHz extender. Still -70 or lower means the T-Deck's built-in antenna is probably bad or blocked.
- Sending again after the Wi-Fi drops. If a question wasn't sent in full, she waits up to 15 seconds for the Wi-Fi and tries up to 3 times. The firmware builds and the bridge ignores the broken first try, but this isn't confirmed on the real T-Deck.
- Reminders on the real T-Deck.
- Weather on the real T-Deck. Open the Weather screen once so there's a forecast, then ask "Will it rain tomorrow?"
- The radio style on the home PC's `gemma4:12b`. The wording was tuned for the laptop's small model, so it may need a change (`SYSTEM_PROMPT` in `cortana_bridge.py`).
- Battery life with Hands-free on.

## Optional extras

Set these in `tools\cortana_bridge\.env` and restart her. `.env.example` explains them. Nothing needs flashing.

- **Memory:** `MEMORY_URL` and `MEMORY_KEY_FILE`. She can save, but not delete.
- **Sales:** `SALES_SITES`, and a `SALES_PASSWORD_...` for each. Anyone holding the T-Deck can ask.

## Known limits

- She can't control anything yet except the to-do list: no lights, locks, timers, calls or messages. She says "Negative" to those on purpose. Without that wording, the small model claimed the front door was locked.
- She sometimes forgets what you told her a moment ago ("Where did I park?"). A bigger model should do better.
- She uses the PC's clock, so on a trip she gives home time.
- After a trip, the weather needs a new GPS fix to be right for the new place.
- The PC has to be awake. If its address changes, run setup again. A fixed address in the router avoids that.

## If something goes wrong

- **Wi-Fi keeps dropping or won't connect:** look at the dBm number in Settings > Wi-Fi. Around -50 is strong; at -80 or lower most connections fail. For details, run `.venv\Scripts\pio.exe device monitor` and read the `Wi-Fi:` lines. Reasons 2 and 39 mean the router didn't answer in time, 201 means the network wasn't found, and 15, 202 or 204 usually mean a wrong password.
- **"Weak Wi-Fi (-88 dBm)":** the connection broke and the signal is too weak. Move closer to the router or add a 2.4 GHz extender. "Lost connection to home PC" means it broke although the signal looked fine.
- **She says your list is unchanged:** she heard something about your list but no clear command. Say it like "add milk to my list". If "add" itself was misheard, a sentence ending in "to my list" is still added.
- **She plays your voice back instead of answering:** `temp_catcher.py`, an early stand-in on the laptop, is running. Run setup and let it close it.
- **Nothing happens:** check the dot by the clock (Hands-free is on), then the bridge window. `false trigger ignored` means she didn't recognize her name. No new line means the T-Deck can't reach the PC.
- **"No answer from ...":** check that Cortana's window is open on the PC, then run `Check Connection.bat`. It looks for the T-Deck on the PC's network and for firewall rules in the way.
- **Setup stops:** it says why, and saves a report without keys in `dist-private\cortana_setup_report.txt`.

## Next ideas

1. Let setup start her with Windows. The home PC has a scheduled task for it, `Cortana Bridge`, made by hand. It has no window and logs to `dist-private\cortana_bridge.log`.
2. Let her do things, starting with Home Assistant, so "Turn on the lights" works.
3. Start speaking before the whole answer is ready.
4. Merge `cortana` into `main`. Until then, `main` doesn't ignore the key files, so don't run `git add .` there.

## Tests

```powershell
tools\cortana_bridge\.venv\Scripts\python.exe -m pip install pytest
tools\cortana_bridge\.venv\Scripts\python.exe -m pytest tools\cortana_bridge\tests
```

235 pass. They don't need a T-Deck, Ollama or a key.
