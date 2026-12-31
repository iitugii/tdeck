"""Sets up Cortana's home side on this Windows PC. Run it by double-clicking "Setup Cortana.bat".

Safe to run again at any time, and on any PC: it looks at the hardware, picks models that fit, installs
only what is missing, tests everything, and leaves Cortana running.

To move to another PC: get this project there (the cortana branch), copy two files over from the old PC,
src/cortana/cortana_secrets.h and tools/cortana_bridge/.env, and run this there. It keeps your settings
and token, picks models for the new hardware, and points the T-Deck at the new PC.

It never prints or saves your keys anywhere except cortana_secrets.h and .env, which git ignores.
"""

import ctypes
import http.client
import io
import json
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[1]
SECRETS = PROJECT / "src" / "cortana" / "cortana_secrets.h"
ENV = HERE / ".env"
REPORT = PROJECT / "dist-private" / "cortana_setup_report.txt"      # a folder git ignores
VOICE = "en_US-amy-medium"
OLLAMA = "http://127.0.0.1:11434"
RULE = "Cortana bridge"

# Smallest graphics memory (GB), language model, download size (GB), and where Whisper runs.
PROFILES = [
    (22, "gemma4:26b", 18, "gpu"),
    (15, "gemma4:12b", 8, "gpu"),
    (11, "gemma4:12b", 8, "cpu"),
    (5.5, "qwen3.5:4b", 3.4, "cpu"),
    (0, "qwen3.5:2b", 2.7, "cpu"),
]
WHISPER = {
    "gpu": {"WHISPER_MODEL": "large-v3-turbo", "WHISPER_DEVICE": "cuda", "WHISPER_COMPUTE": "float16"},
    "cpu": {"WHISPER_MODEL": "base.en", "WHISPER_DEVICE": "cpu", "WHISPER_COMPUTE": "int8"},
}
MIN_NVIDIA_DRIVER = 531

report = []


class Stop(Exception):
    """Something only the user can fix. The message says what to do."""


def say(text=""):
    print(text, flush=True)
    report.append(text)


def step(text):
    say(f"\n== {text}")


def yes(question):
    answer = input(f"{question} [Y/n] ").strip().lower()
    report.append(f"{question} -> {answer or 'y'}")
    return answer in ("", "y", "yes")


def output_of(*command):
    """What a command prints, or "" if it is missing or fails."""
    try:
        done = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return ""
    return done.stdout.strip() if done.returncode == 0 else ""


def run(what, *command, cwd=HERE):
    if subprocess.run([str(part) for part in command], cwd=cwd).returncode != 0:
        raise Stop(f"{what} didn't finish. The messages above say why. Fix that, then run this again.")


# ------------------------------------------------------------------ this PC
def find_gpu():
    """(name, memory in GB, driver version) of the biggest NVIDIA card, or None."""
    exe = shutil.which("nvidia-smi") or r"C:\Windows\System32\nvidia-smi.exe"
    cards = []
    for line in output_of(exe, "--query-gpu=name,memory.total,driver_version", "--format=csv,noheader,nounits").splitlines():
        parts = [part.strip() for part in line.split(",")]
        if len(parts) == 3 and parts[1].isdigit():
            cards.append((parts[0], int(parts[1]) / 1024, parts[2]))
    return max(cards, key=lambda card: card[1], default=None)


def ram_gb():
    class Status(ctypes.Structure):
        _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [
            (name, ctypes.c_ulonglong) for name in ("total", "free", "ptotal", "pfree", "vtotal", "vfree", "extra")]
    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.total / 2**30


def pick_profile(gpu):
    memory = gpu[1] if gpu else 0
    return next(profile for profile in PROFILES if memory >= profile[0])


def my_addresses():
    """This PC's addresses, the one used for the network first."""
    found = []
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("192.0.2.1", 9))      # sends nothing; just asks which address would be used
        found.append(probe.getsockname()[0])
    except OSError:
        pass
    finally:
        probe.close()
    try:
        found += [info[4][0] for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)]
    except OSError:
        pass
    return [address for address in dict.fromkeys(found) if not address.startswith("127.")]


# ----------------------------------------------------------------- settings
def read_define(text, name):
    match = re.search(rf'^[ \t]*#define[ \t]+{name}[ \t]+"?([^"\s]+)', text, re.M)
    return match.group(1) if match else ""


def set_define(text, name, value, quoted=True):
    new = f'"{value}"' if quoted else str(value)
    changed, count = re.subn(rf'^([ \t]*#define[ \t]+{name}[ \t]+)("[^"]*"|\S+)',
                             lambda match: match.group(1) + new, text, count=1, flags=re.M)
    return changed if count else text.rstrip("\n") + f"\n#define {name} {new}\n"


def good_token(token):
    return len(token) >= 16 and not token.startswith(("change-me", "paste-a-long"))


def read_env():
    values = {}
    if ENV.exists():
        for line in ENV.read_text(encoding="utf-8-sig").splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                key, value = line.split("=", 1)
                values[key.strip()] = value.strip()
    return values


def write_env(changes):
    """Changes only the given settings. Everything else you set by hand stays."""
    source = ENV if ENV.exists() else HERE / ".env.example"
    lines = source.read_text(encoding="utf-8-sig").splitlines()
    left = dict(changes)
    for number, line in enumerate(lines):
        key = line.split("=", 1)[0].strip()
        if "=" in line and key in left:
            lines[number] = f"{key}={left.pop(key)}"
    lines += [f"{key}={value}" for key, value in left.items()]
    ENV.write_text("\n".join(lines) + "\n", encoding="utf-8")


def match_tdeck_settings():
    """Makes the T-Deck's settings and this PC agree. Returns (address, port, token, needs_flashing)."""
    addresses = my_addresses()
    if not addresses:
        raise Stop("This PC isn't on a network. Connect it to the same Wi-Fi as the T-Deck, then run this again.")
    flash = False
    if SECRETS.exists():
        text = SECRETS.read_text(encoding="utf-8-sig")
    else:
        text = (SECRETS.parent / "cortana_secrets.example.h").read_text(encoding="utf-8")
        text = set_define(text, "CORTANA_WG_ENABLED", 0, quoted=False)     # until the tunnel is set up
        say("Making cortana_secrets.h, the T-Deck's private settings.")
        flash = True
    before = text

    token = read_define(text, "CORTANA_TOKEN")
    if not good_token(token):
        token = read_env().get("CORTANA_TOKEN", "")
        token = token if good_token(token) else secrets.token_urlsafe(32)
        text = set_define(text, "CORTANA_TOKEN", token)

    host = read_define(text, "CORTANA_BRIDGE_HOST")
    if host in addresses:
        say(f"The T-Deck already points at this PC ({host}).")
    elif not SECRETS.exists() or yes(f"The T-Deck points at {host or 'nothing'}. This PC is {addresses[0]}. Point it here?"):
        host = addresses[0]
        text = set_define(text, "CORTANA_BRIDGE_HOST", host)
    else:
        say(f"Left the T-Deck pointing at {host}.")
        host = addresses[0]
    port = read_define(text, "CORTANA_BRIDGE_PORT") or "8765"
    text = text if read_define(text, "CORTANA_BRIDGE_PORT") else set_define(text, "CORTANA_BRIDGE_PORT", port, quoted=False)

    if text != before or flash:
        SECRETS.write_text(text, encoding="utf-8")
        flash = True
    return host, int(port), token, flash


# ----------------------------------------------------------------- web calls
def call(url, body=None, token="", headers=None, timeout=300):
    head = {"X-Cortana-Device": "setup-test", **(headers or {})}
    if token:
        head["Authorization"] = f"Bearer {token}"
    if isinstance(body, dict):
        body = json.dumps(body).encode()
        head["Content-Type"] = "application/json"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))   # never through a proxy
    with opener.open(urllib.request.Request(url, data=body, headers=head), timeout=timeout) as reply:
        return reply.read()


def answers(url):
    try:
        return json.loads(call(url, timeout=3))
    except (OSError, ValueError, http.client.HTTPException):
        return None


def wait_for(url, seconds, process=None):
    end = time.time() + seconds
    while time.time() < end:
        found = answers(url)
        if found:
            return found
        if process is not None and process.poll() is not None:
            return None
        time.sleep(1)
    return None


def port_owners(port):
    """{process number: program name} for everything on this PC that is waiting for calls on the port."""
    owners = {}
    for line in output_of("netstat", "-ano", "-p", "TCP").splitlines():
        parts = line.split()       # TCP  192.168.1.20:8765  0.0.0.0:0  LISTENING  1234
        if len(parts) == 5 and parts[1].endswith(f":{port}") and parts[2].endswith(":0") and parts[4].isdigit():
            row = output_of("tasklist", "/FI", f"PID eq {parts[4]}", "/FO", "CSV", "/NH")
            owners[parts[4]] = row.split('","')[0].strip('"') if row.startswith('"') else "unknown"
    return owners


def free_the_port(port):
    closed = False
    while True:
        found = answers(f"http://127.0.0.1:{port}/health")
        addresses = my_addresses()
        if not found and addresses:           # the stand-in only listens on the network address
            found = answers(f"http://{addresses[0]}:{port}/health")
        with socket.socket() as probe:
            busy = probe.connect_ex(("127.0.0.1", port)) == 0
        owners = port_owners(port)
        if not found and not busy and not owners:
            return
        ours = found and owners and all(name.lower().startswith("python") for name in owners.values())
        name = ("The temporary voice catcher" if found and found.get("temporary") else "Cortana" if found
                else f"Another program ({', '.join(owners.values()) or 'unknown'})")
        say(f"{name} is already running on port {port}.")
        if closed:
            say("Closing it didn't work, or something started it again. If another assistant or a VS Code "
                "terminal runs it, stop it there. Restarting the PC also works.")
        elif ours and yes("It may be running without a window. Close it now?"):
            for number in owners:
                output_of("taskkill", "/F", "/PID", number)
            closed = True
            time.sleep(2)
            continue
        input("Close it, then press Enter here. ")
        closed = False


# ------------------------------------------------------------------ installs
def install_packages(whisper):
    python = HERE / ".venv" / ("Scripts" if os.name == "nt" else "bin") / ("python.exe" if os.name == "nt" else "python")
    if not output_of(str(python), "-c", "print(1)"):
        run("Making the Python folder", sys.executable, "-m", "venv", "--clear", HERE / ".venv")
    wanted = []
    for line in (HERE / "requirements.txt").read_text(encoding="utf-8").splitlines():
        name = line.split("#")[0].strip()
        if name and (whisper == "gpu" or not name.startswith("nvidia-")):
            wanted.append(name)
    say("Installing. This can take a few minutes without showing anything.")
    run("Installing the Python packages", python, "-m", "pip", "install", "--disable-pip-version-check", "-q", *wanted)
    if not all((HERE / "voices" / f"{VOICE}{end}").exists() for end in (".onnx", ".onnx.json")):
        run("Downloading the voice", python, "-m", "piper.download_voices", VOICE, "--download-dir", HERE / "voices")
    return python


def find_ollama():
    places = [shutil.which("ollama")] + [
        os.path.join(os.environ[root], *rest) for root, *rest in
        (("LOCALAPPDATA", "Programs", "Ollama", "ollama.exe"), ("ProgramFiles", "Ollama", "ollama.exe")) if root in os.environ]
    return next((place for place in places if place and os.path.exists(place)), None)


def start_ollama():
    exe = find_ollama()
    if exe is None:
        if not shutil.which("winget"):
            raise Stop("Install Ollama from https://ollama.com/download, then run this again.")
        say("Installing Ollama.")
        run("Installing Ollama", "winget", "install", "--id", "Ollama.Ollama", "-e",
            "--accept-package-agreements", "--accept-source-agreements")
        exe = find_ollama()
        if exe is None:
            raise Stop("Ollama was installed, but Windows can't find it yet. Restart the PC, then run this again.")
    if not answers(f"{OLLAMA}/api/version"):
        tray = Path(exe).with_name("ollama app.exe")
        subprocess.Popen([str(tray)] if tray.exists() else [exe, "serve"], stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         creationflags=getattr(subprocess, "DETACHED_PROCESS", 0))
    version = wait_for(f"{OLLAMA}/api/version", 60)
    if not version:
        raise Stop("Ollama is installed but isn't answering. Open Ollama from the Start menu, then run this again.")
    say(f"Ollama {version.get('version', '?')} is running.")
    return exe


def get_model(ollama, model):
    have = {entry["name"] for entry in (answers(f"{OLLAMA}/api/tags") or {}).get("models", [])}
    if model in have or f"{model}:latest" in have:
        say(f"{model} is already downloaded.")
    else:
        run(f"Downloading {model}", ollama, "pull", model)
        say(f"{model} downloaded.")


def open_firewall(port):
    def allowed():
        return output_of("netsh", "advfirewall", "firewall", "show", "rule", f"name={RULE}")
    if str(port) in allowed():
        say("The Windows firewall already lets the T-Deck in.")
        return
    say("Windows will ask for permission to let devices on your own network reach Cortana. Choose Yes.")
    private = "Public" not in output_of("powershell", "-NoProfile", "-Command", "(Get-NetConnectionProfile).NetworkCategory")
    rule = (f'advfirewall firewall add rule name="{RULE}" dir=in action=allow protocol=TCP localport={port} '
            f'remoteip=localsubnet profile={"private" if private else "any"}')
    ctypes.windll.shell32.ShellExecuteW(None, "runas", "netsh", rule, None, 0)
    for _ in range(10):
        time.sleep(1)
        if str(port) in allowed():
            say("Allowed, for your own network only.")
            return
    say("NOT allowed yet, so the T-Deck may say \"Can't reach home PC\". Run this again and choose Yes.")


# -------------------------------------------------------------------- tests
def test_everything(base, token, address, port):
    """The same calls the T-Deck makes, with Cortana's own voice standing in for yours."""
    failed = []

    def check(name, test):
        started = time.time()
        try:
            good, detail = test()
        except urllib.error.HTTPError as error:
            good, detail = False, f"{error.code} {error.read().decode(errors='replace')[:200]}"
        except (OSError, ValueError, KeyError, http.client.HTTPException) as error:
            good, detail = False, str(error)
        say(f"  {'OK  ' if good else 'FAIL'}  {name}  ({time.time() - started:.1f} s)  {detail}")
        if not good:
            failed.append(name)

    def ask():
        reply = json.loads(call(f"{base}/v1/cortana/ask", {"text": "Say hello in five words.", "speak": True}, token))
        sound = call(base + reply["audio"], token=token) if reply["audio"] else b""
        return bool(reply["reply"]) and len(sound) > 8000, reply["reply"]

    def spoken(sentence):
        with wave.open(io.BytesIO(call(f"{base}/v1/audio/speech", {"input": sentence}, token))) as sound:
            pcm = sound.readframes(sound.getnframes())
        quiet = bytes(16000)                  # half a second
        return json.loads(call(f"{base}/v1/cortana/talk", quiet + pcm + quiet, token,
                               {"Content-Type": "audio/l16; rate=16000; channels=1", "X-Cortana-Wake": "1"}))

    def wake():
        reply = spoken("Cortana, what is two plus two?")
        return bool(reply.get("wake", True) and reply["reply"]), f"heard \"{reply['transcript']}\", said \"{reply['reply']}\""

    def ignore():
        return spoken("We went to Montana last summer.").get("wake") is False, "a similar word is ignored"

    def network():
        found = answers(f"http://{address}:{port}/health")
        if found and "llm" not in found:      # Windows lets two programs share a port, and the stand-in would win
            return False, "the temporary voice catcher answers there instead of Cortana. Stop it, then run this again"
        return bool(found), f"{address}:{port}"

    check("Reachable at the address the T-Deck uses", network)
    check("Answers a typed question out loud (the first one is slow)", ask)
    check("Answers again at normal speed", ask)
    check('Hears "Cortana" and answers', wake)
    check("Ignores a false trigger", ignore)
    try:
        call(f"{base}/v1/cortana/reset", b"", token)
    except OSError:
        pass
    return failed


def flash_tdeck():
    pio = PROJECT / ".venv" / "Scripts" / "pio.exe"
    if not pio.exists():
        say("The T-Deck needs flashing once with its new settings. From the project folder: pio run -t upload")
        return
    if yes("The T-Deck's settings changed, so it needs flashing. Is it plugged into this PC with USB, ready to flash?"):
        run("Flashing the T-Deck", pio, "run", "-e", "tdeck_plus", "-t", "upload", cwd=PROJECT)
        say("T-Deck flashed.")
    else:
        say("Later, run this from the project folder: .venv\\Scripts\\pio.exe run -e tdeck_plus -t upload")


def main():
    step("This PC")
    gpu = find_gpu()
    say(f"Graphics: {gpu[0]}, {gpu[1]:.0f} GB, driver {gpu[2]}" if gpu else "Graphics: no NVIDIA card found")
    say(f"Memory: {ram_gb():.0f} GB, processor threads: {os.cpu_count()}, Python {sys.version.split()[0]}")
    if gpu and float(re.match(r"\d+", gpu[2]).group()) < MIN_NVIDIA_DRIVER:
        say(f"This NVIDIA driver is old. Ollama needs {MIN_NVIDIA_DRIVER} or newer to use the card, so update it from "
            "nvidia.com or GeForce Experience. Cortana works without it, only slower.")

    env = read_env()
    card = gpu[0] if gpu else "none"
    _, model, size, whisper = pick_profile(gpu)
    if env.get("LLM_MODEL") and env.get("CORTANA_SETUP_GPU") == card:
        model = env["LLM_MODEL"]                 # your own choice on this PC wins
        whisper = "gpu" if env.get("WHISPER_DEVICE") == "cuda" else "cpu"
        say(f"Keeping your settings: {model}, Whisper {env.get('WHISPER_MODEL')} on the {whisper.upper()}")
        choices = {}
    else:
        say(f"Picked for this PC: {model} (about {size} GB to download), Whisper {WHISPER[whisper]['WHISPER_MODEL']} "
            f"on the {whisper.upper()}")
        choices = {"LLM_MODEL": model, "CORTANA_SETUP_GPU": card, **WHISPER[whisper]}

    step("T-Deck settings")
    address, port, token, needs_flashing = match_tdeck_settings()
    free_the_port(port)
    write_env({"CORTANA_TOKEN": token, "CORTANA_PORT": port, **choices})

    step("Python packages and voice")
    python = install_packages(whisper)
    say("Ready.")

    step("Language model")
    get_model(start_ollama(), model)

    step("Firewall")
    open_firewall(port)

    step("Starting Cortana")
    bridge = subprocess.Popen([str(python), "cortana_bridge.py"], cwd=HERE)
    try:
        base = f"http://127.0.0.1:{port}"
        if not wait_for(f"{base}/health", 90, bridge):
            raise Stop("Cortana didn't start. The messages above say why.")

        step("Testing (the first run also downloads Whisper)")
        failed = test_everything(base, token, address, port)
        placed = next((line for line in output_of(find_ollama(), "ps").splitlines() if line.startswith(model)), "")
        say(f"  Ollama: {' '.join(placed.split())}")
        say(f"\n{len(failed)} test(s) failed." if failed else "\nEverything works on this PC.")
        save_report()

        if needs_flashing:
            step("T-Deck")
            flash_tdeck()
        say("\nCortana is running. Leave this window open and try the T-Deck.")
        say("Next time, start her with start_bridge.bat.")
        save_report()
        bridge.wait()
    finally:
        if bridge.poll() is None:
            bridge.terminate()


def save_report():
    REPORT.parent.mkdir(exist_ok=True)
    REPORT.write_text(time.strftime("%Y-%m-%d %H:%M\n") + "\n".join(report) + "\n", encoding="utf-8")


if __name__ == "__main__":
    try:
        main()
    except Stop as problem:
        say(f"\nSTOPPED: {problem}")
        save_report()
        sys.exit(1)
    except KeyboardInterrupt:
        say("\nStopped.")
        save_report()
    except Exception as error:
        import traceback
        report.append(traceback.format_exc())
        say(f"\nSomething unexpected went wrong: {error}")
        save_report()
        say(f"Details are in {REPORT}")
        sys.exit(1)
