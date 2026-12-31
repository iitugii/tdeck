# Cortana on the T-Deck Plus: build plan

An assistant on the T-Deck Plus that talks to a local LLM on the home PC (VENGEANCE). Hold Talk, type, or turn on **Hands-free** and say "Cortana".
It works over home Wi-Fi, and over a phone hotspot or hotel Wi-Fi through a WireGuard tunnel home.
Cellular (T-Deck Max or similar) can come later without changing the protocol.

```
T-Deck Plus                                   Home PC (Windows 11)
  hold Talk -> record 16 kHz PCM (PSRAM)        cortana_bridge.py  (port 8765, token required)
  POST /v1/cortana/talk  ───── Wi-Fi ─────────►   1. faster-whisper  speech -> text  (GPU, CPU fallback)
     (home LAN directly, or WireGuard tunnel      2. Ollama          text -> reply   (localhost:11434)
      to the UniFi gateway when away)             3. Piper           reply -> speech
  ◄── JSON {transcript, reply, audio}
  GET audio -> stream to the speaker
  show "You:" and the reply on screen
```

## 1. T-Deck Plus audio hardware (from LilyGO's repo and wiki)

| Part | Detail |
|---|---|
| Mic | Mic array into an ES7210 ADC, I2C address 0x40 on SDA 18 / SCL 8 |
| Mic I2S (port 1) | MCLK 48, SCK 47, LRCK 21, DIN 14. 16 kHz, 16-bit, two channels mixed down to one, LilyGO's gain settings |
| Speaker I2S (port 0) | BCK 7, WS 5, DOUT 6. Powered through GPIO10 (main.cpp already sets it HIGH) |
| Keyboard | ESP32-C3 at I2C 0x55. It reports key presses only, no releases |

Quirks that shape the design:
- **Mic on means no trackball click.** LilyGO: "If microphone is enabled, the middle trackball button (GPIO0) is not available." So the mic only runs while the Cortana screen is open or Hands-free is on, and `main.cpp` skips GPIO0 then. Enter does the same job as the click.
- **No hold-to-talk on the keyboard**, because it never reports a release. Push-to-talk is the on-screen **Talk** button (press and hold, let go to send). On the keyboard, **Enter on an empty line** starts listening and Enter again stops it. Recording also stops after 1.5 s of quiet once you've spoken, or at 20 s.
- **Typing works too:** type a question and press Enter. The keyboard sends CR (13) for Enter and LVGL expects LF (10), so `main.cpp` translates it. Enter now also presses the selected item on every other screen, like the trackball click.
- Your platform pin (espressif32 6.12.0) is Arduino core 2.0.17, which still has the legacy I2S driver that LilyGO's examples use, so the code uses that.

## 2. Firmware (drops into iitugii/tdeck)

New files on this branch:

| File | What it does |
|---|---|
| `src/cortana/cortana_audio.*` | ES7210 mic on/off, speaker output, beeps |
| `src/cortana/cortana_link.*` | Reaches the bridge: direct on home Wi-Fi, WireGuard tunnel otherwise |
| `src/cortana/cortana_client.*` | Worker task on core 0: record, upload, parse reply, stream audio. UI never blocks |
| `src/cortana/cortana_secrets.example.h` | Copy to `cortana_secrets.h` (git-ignored) and fill in |
| `src/cortana/cortana_handsfree.*` | The Hands-free switch, the dot by the clock, and the pop-up on other screens |
| `src/screens/cortana_screen.*` | LVGL screen: Back, New (forget conversation), Hands-free, chat panel, mic level bar, text box, Talk button |
| `lib/cortana_wake/` | Hears "Cortana" on the device. See its README for sources and licenses |
| `lib/es7210/` | LilyGO's ES7210 driver (Espressif MIT license), unchanged |

Edits to existing files:
- `screen_manager.h/.cpp`: new `AppScreen::Cortana` and its case.
- `home_screen.cpp`: a **Cortana** tile (original speech-bubble icon) takes the **Brief** slot, since Brief is still a placeholder. Easy to move if you'd rather keep Brief.
- `main.cpp`: trackball ignores GPIO0 while the mic is on, and the keyboard's Enter key works.
- `platformio.ini`: adds `ciniml/WireGuard-ESP32@^0.1.5`.
- `scripts/merge_bins.py`: a build that contains your keys goes to `dist-private/` instead of `dist/`.
- `.gitignore`: ignores `cortana_secrets.h`, `dist-private/`, and the bridge's `.env` and `voices/`.

To use it:
```
cd tdeck
git checkout cortana
copy src\cortana\cortana_secrets.example.h src\cortana\cortana_secrets.h   (then edit it)
pio run -t upload
```

**Keep your keys off GitHub.** This repo is public, and the firmware you build has your WireGuard private key and bridge token inside it.
- Put keys only in `cortana_secrets.h`, never in `cortana_secrets.example.h`, which git tracks.
- Builds with keys land in `dist-private/`. Don't share or commit those files. The ones in `dist/` have no keys, and don't include Cortana yet.
- `main` doesn't have these ignore rules until this branch is merged. Until then, don't run `git add .` or `git add -A` on `main` in a folder that holds your keys.

The whole firmware compiles and links with Espressif's toolchain for core 2.0.17. It hasn't run on a T-Deck yet, so the first on-device run is the real test. If the mic is too quiet, raise `CORTANA_MIC_GAIN_SHIFT`; if the speaker is too loud, lower `CORTANA_SPEAKER_VOLUME`.

### Hands-free: "Cortana, ..."

Turn it on with the **Hands-free** button on the Cortana screen. It's off by default, and the T-Deck remembers it.

- It works on every screen, including the lock screen. A small dot by the clock means the mic is on.
- Say it in one go ("Cortana, turn off the lights"), or say "Cortana", wait for the beep, and ask.
- She stops recording after 1 second of quiet, or 12 seconds. Tap the pop-up to stop her.
- She doesn't listen for her name while she's talking, or for about a second after.

How it works:
1. The T-Deck checks its own mic for "Cortana" 50 times a second. No audio leaves it until it hears the name.
2. It then sends the last 1.5 seconds plus the rest of the sentence to the bridge, over the same link as Talk.
3. The bridge transcribes it with Whisper and checks that "Cortana" is really in there. If not, nothing happens, and what was overheard isn't logged or kept.

| Tested here, with 27 synthetic voices | Result |
|---|---|
| T-Deck detector hears "Cortana, ..." | 51 of 54 |
| T-Deck detector fooled by ordinary talk | 3 times in 12 minutes |
| Bridge accepts a real "Cortana" | 54 of 54 |
| Bridge fooled by similar words (Montana, cortado, Santana...) | 0 of 27 |

The detector gives the same results on Espressif's ESP32-S3 emulator. It hasn't run on a real T-Deck yet, so these need checking there:
- **CPU:** for the first few seconds the serial monitor shows `wake word uses N% of one core`. At 90% or more, Hands-free turns itself off.
- **Battery:** the mic and processor stay on, so it drains faster.
- **After a crash:** Hands-free turns itself off on the next start, so it can't cause a restart loop.

If she misses you, lower `cortanaModelCutoff` in `lib/cortana_wake/src/cortana_model.h` a little (0.97 to 0.9). If the pop-up appears too often by mistake, raise it. A model trained on your own voice can replace this one; the README in `lib/cortana_wake/` says how.

**Update the bridge too.** The name check is in `cortana_bridge.py`, so restart the bridge after you pull. An older one answers false triggers.

## 3. Home stack on the Windows PC

Nothing is installed yet, so this is the order:

**a. LLM server: Ollama** (default pick). Simple Windows installer, an OpenAI-compatible API at `http://127.0.0.1:11434/v1`, and it spreads a model across both GPUs by itself once the 3090 is in. It stays bound to localhost; only the bridge is reachable from the network. LM Studio also works: set `LLM_BASE_URL=http://127.0.0.1:1234/v1`.
1. Install from ollama.com (or `winget install Ollama.Ollama`).
2. Pull a model: `ollama pull gemma4:12b`
3. Optional, faster first answer: set the user environment variable `OLLAMA_KEEP_ALIVE=-1` so the model stays loaded.

Model picks (sizes are Q4 downloads per whatllm.org and morphllm.com, checked Dec 2026; confirm the tags on ollama.com/library):

| GPU memory | Model | Size | Why |
|---|---|---|---|
| RTX 5080 16 GB (now) | `gemma4:12b` | ~8 GB | Leaves room for Whisper on the same card; quick replies |
| 16 GB, alternative | `gpt-oss:20b` | ~14 GB | Smarter, but fills the card, so Whisper may fall back to CPU |
| 5080 + 3090, ~40 GB | `gemma4:26b-a4b-it-q4_K_M` | ~18 GB | Mixture-of-experts, so fast for its size; fits on the 3090 alone |
| ~40 GB, alternative | `qwen3.6:35b-a3b-q4_K_M` | ~24 GB | Stronger reasoning; Qwen models can "think" first, which adds delay (the bridge strips the thinking text) |

Change models any time with `LLM_MODEL` in the bridge's `.env`.

Models that "think" first spend `LLM_MAX_TOKENS` on that hidden text too. The bridge asks for no thinking (`LLM_REASONING_EFFORT=none`) and allows 1024 tokens. `gpt-oss` can't turn thinking off, so Ollama uses its lowest setting. If a model still runs out, Cortana says she didn't come up with an answer, and the bridge window shows why.

**b. The bridge** (`tools/cortana_bridge/`): Python 3.12, FastAPI, faster-whisper `large-v3-turbo`, Piper voice `en_US-amy-medium`.
1. Install Python 3.12 from python.org.
2. In `tools\cortana_bridge\`, run `powershell -ExecutionPolicy Bypass -File .\setup_windows.ps1`. It makes a venv, installs the packages, downloads the voice and writes `.env` with a random token, which it prints. That token goes in `cortana_secrets.h`.
3. Start it with `start_bridge.bat`, then open `http://localhost:8765/health`.
4. Allow port 8765 through Windows Firewall for your LAN and the tunnel subnet only, for example:
   `New-NetFirewallRule -DisplayName "Cortana bridge" -Direction Inbound -Protocol TCP -LocalPort 8765 -RemoteAddress LocalSubnet,192.168.3.0/24 -Action Allow`
5. Later: run it at logon with Task Scheduler so it's always up.

Whisper tries the GPU first and falls back to CPU if CUDA libraries won't load. The RTX 5080 is a new architecture; if Whisper won't use it, set `WHISPER_DEVICE_INDEX` to the 3090 once it's in, which is well supported.

The bridge also exposes OpenAI-style `/v1/audio/transcriptions` and `/v1/audio/speech`, so a phone app or anything else can reuse it later.

## 4. The link home: WireGuard to the UniFi gateway

Tailscale can't run on an ESP32, and a Tailscale peer can't talk to plain WireGuard, so the T-Deck uses plain WireGuard (the `WireGuard-ESP32` library) to your UniFi gateway's built-in WireGuard VPN server. The phone hotspot only needs outbound UDP, which carriers allow.

1. UniFi Network: Settings > VPN > VPN Server > create a **WireGuard** server (port 51820, a subnet like 192.168.3.0/24).
2. Add a client called `tdeck` and download its config file.
3. Copy into `cortana_secrets.h`: Address -> `CORTANA_WG_LOCAL_IP`, PrivateKey -> `CORTANA_WG_PRIVATE_KEY`, peer PublicKey -> `CORTANA_WG_PEER_PUBLIC_KEY`, Endpoint host/port -> `CORTANA_WG_ENDPOINT` / `CORTANA_WG_PORT`.
4. Give the PC a fixed DHCP reservation and put that address in `CORTANA_BRIDGE_HOST`.

Things to check:
- The library has **no preshared-key support**. If UniFi's client config has a `PresharedKey` line, the tunnel won't connect. Fallback: run the WireGuard server on the PC itself (WireGuard for Windows) and forward UDP 51820 to it.
- If your home internet is behind carrier NAT (the gateway's WAN IP differs from what whatismyip shows), inbound WireGuard won't work; tell me and we'll use another route.
- If your home IP changes, turn on Dynamic DNS in UniFi and use that name as the endpoint.
- If a hotel Wi-Fi uses the same subnet as your home LAN, the PC's address is ambiguous. An uncommon home subnet avoids that.
- Never port-forward 8765. The bridge is reachable only on the LAN and through the tunnel.

On the device the link logic is: try the PC directly (home Wi-Fi); if no answer, wait for the clock to be set (your clock service already runs SNTP), start the tunnel, and try again through it.

## 5. First test, in order

1. PC: `ollama run gemma4:12b "hello"` answers.
2. PC: start the bridge; `/health` shows the model.
3. T-Deck on home Wi-Fi: open Cortana, type "hello", press Enter. You should see and hear a reply (status shows "Home Wi-Fi").
4. Hold Talk, wait for the beep, and speak. Keep holding and talking once to check the mic: it should cut off at about 20 seconds, and the serial monitor should show about 16 samples per ms. If it cuts off at 10 seconds, the mic channels are wrong.
5. Turn on Hands-free, go to the home screen, and say "Cortana, what time is it?"
6. Phone hotspot: same tests; status shows "Tunnel".

## 6. Later

- Cellular: the T-Deck Max or a 4G board gives the ESP32 a network connection through `esp_modem`; the bridge and tunnel stay the same.
- Streaming replies (start speaking before the whole answer is ready), and tools (Home Assistant, Hydros, salon numbers) on the bridge side.
