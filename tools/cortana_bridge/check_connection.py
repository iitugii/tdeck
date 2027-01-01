"""Finds out why the T-Deck says "No answer from ..." or "Can't reach home PC". Run it by double-clicking "Check Connection.bat".

It looks for the T-Deck on this PC's network and for Windows firewall rules in the way, says which one it is, and
offers to fix the firewall. It changes nothing without asking. The report has no keys in it.
"""

import ipaddress
import json
import re
from concurrent.futures import ThreadPoolExecutor

import setup_cortana as setup
from setup_cortana import HERE, PROJECT, RULE, SECRETS, answers, my_addresses, output_of, read_define, report, say, step, yes

setup.REPORT = PROJECT / "dist-private" / "cortana_connection_report.txt"


def tdeck_macs():
    """The Wi-Fi addresses of the ESP32-S3 boards that were ever plugged into this PC. Their USB name is that address."""
    listing = output_of("reg", "query", r"HKLM\SYSTEM\CurrentControlSet\Enum\USB\VID_303A&PID_1001")
    return sorted({m.upper() for m in re.findall(r"\\((?:[0-9A-F]{2}:){5}[0-9A-F]{2})\s*$", listing, re.I | re.M)})


def neighbours(address):
    """{hardware address: IP address} of what answers on this PC's part of the network."""
    network = ipaddress.ip_network(f"{address}/24", strict=False)
    for _ in range(2):          # a T-Deck that is saving power may miss the first one
        with ThreadPoolExecutor(64) as pool:
            list(pool.map(lambda host: output_of("ping", "-n", "1", "-w", "700", str(host)), network.hosts()))
    found = {}
    for ip, mac in re.findall(r"(\d+\.\d+\.\d+\.\d+)\s+((?:[0-9a-f]{2}-){5}[0-9a-f]{2})", output_of("arp", "-a"), re.I):
        if ipaddress.ip_address(ip) in network and not mac.lower().startswith(("ff-ff", "01-00")):
            found[mac.upper().replace("-", ":")] = ip
    return found


def powershell(command):
    assert '"' not in command          # they would be lost on the way
    return output_of("powershell", "-NoProfile", "-Command", command)


def blocking_rules(port):
    """Firewall rules that block Python or Cortana's port. A block always wins over Cortana's own rule."""
    text = powershell(
        "@(Get-NetFirewallRule -Direction Inbound -Action Block -Enabled True | ForEach-Object { "
        "$a = $_ | Get-NetFirewallApplicationFilter; $p = $_ | Get-NetFirewallPortFilter; "
        "@{name=[string]$_.DisplayName; profile=[string]$_.Profile; program=[string]$a.Program; "
        "protocol=[string]$p.Protocol; port=[string]$p.LocalPort} }) | ConvertTo-Json -Compress")
    try:
        rules = json.loads(text or "[]")
    except ValueError:
        say("Couldn't read the firewall's rules.")
        return []
    rules = rules if isinstance(rules, list) else [rules]
    def in_the_way(rule):
        program = rule["program"].lower()
        if program.endswith(("\\python.exe", "\\pythonw.exe")):
            return rule["protocol"] in ("TCP", "Any", "6", "")
        return program in ("any", "") and str(port) in re.split(r"[ ,]", rule["port"])
    return [rule for rule in rules if in_the_way(rule)]


def as_administrator(rule):
    setup.ctypes.windll.shell32.ShellExecuteW(None, "runas", "netsh", rule, None, 0)
    setup.time.sleep(6)


def check():
    text = SECRETS.read_text(encoding="utf-8-sig") if SECRETS.exists() else ""
    host, port = read_define(text, "CORTANA_BRIDGE_HOST"), int(read_define(text, "CORTANA_BRIDGE_PORT") or 8765)
    addresses = my_addresses()

    step("This PC")
    say(f"Addresses: {', '.join(addresses) or 'none'}. The T-Deck was told to use {host or 'nothing'}:{port}.")
    kinds = powershell("Get-NetConnectionProfile | ForEach-Object { $_.InterfaceAlias + ': ' + $_.NetworkCategory }").strip()
    say(f"Networks: {'; '.join(kinds.splitlines()) or 'unknown'}")
    if not addresses:
        raise setup.Stop("This PC isn't on a network.")
    if host not in addresses:
        raise setup.Stop("The T-Deck points at another address than this PC's. Run Setup Cortana.bat again and flash the T-Deck.")
    health = answers(f"http://{host}:{port}/health")
    say(f"Cortana: {'running' if health and 'llm' in health else 'NOT running'}")
    if not health:
        raise setup.Stop("Start Cortana with start_bridge.bat first, then run this again.")

    step("Looking for the T-Deck on this PC's network. This takes a few seconds")
    boards = tdeck_macs()
    if not boards:
        raise setup.Stop("Plug the T-Deck into this PC with USB once, so I know which device to look for. Then run this again.")
    near = neighbours(host)
    here = {mac: near[mac] for mac in boards if mac in near}
    say(f"{len(near)} devices answered. Boards seen on USB: {', '.join('..' + mac[-8:] for mac in boards)}")

    step("Firewall")
    rule = output_of("netsh", "advfirewall", "firewall", "show", "rule", f"name={RULE}")
    has_rule = str(port) in rule
    profiles = re.search(r"Profiles:\s*(.+)", rule)
    say(f"Cortana's rule: {'there, for ' + profiles.group(1).strip() if has_rule and profiles else 'there' if has_rule else 'MISSING'}")
    all_blocked = "BlockInboundAlways" in output_of("netsh", "advfirewall", "show", "allprofiles", "firewallpolicy")
    blocks = blocking_rules(port)
    for block in blocks:
        say(f"In the way: \"{block['name']}\" blocks {block['program']} ({block['profile']})")
    if not blocks:
        say("No rule that blocks Python or this port.")
    if all_blocked:
        say("Windows is set to block ALL incoming connections, including allowed ones.")

    step("Result")
    if not here:
        say("The T-Deck is NOT on this PC's network.")
        say(f"This PC is on {host.rsplit('.', 1)[0]}.x. Make sure the T-Deck is on and connected to Wi-Fi from the same router,")
        say("not a guest network, a phone's hotspot or another router. On the T-Deck: Settings > Wi-Fi.")
    else:
        say(f"The T-Deck is on this PC's network, at {', '.join(here.values())}, so Wi-Fi is fine.")
        if blocks or all_blocked or not has_rule:
            say("This PC's firewall is what stops it.")
    fixed = False
    if not has_rule or (profiles and "Public" in kinds and "Public" not in profiles.group(1)):
        if yes("Let the T-Deck reach Cortana, from your own network only? Windows will ask for permission."):
            as_administrator(f'advfirewall firewall add rule name="{RULE}" dir=in action=allow protocol=TCP localport={port} '
                             "remoteip=localsubnet profile=any")
            fixed = True
    for program in dict.fromkeys(block["program"] for block in blocks if block["program"].lower() not in ("any", "")):
        say(f"Windows blocks {program} from the network, and that overrides Cortana's rule.")
        say("Turning the block off lets other devices reach any Python program that has an allow rule, not only Cortana.")
        if input("Type yes to turn that block off: ").strip().lower() in ("y", "yes"):
            names = {block["name"] for block in blocks if block["program"] == program}
            for name in names:
                as_administrator(f'advfirewall firewall set rule name="{name}" dir=in program="{program}" new enable=no')
            fixed = True
    if all_blocked:
        say("To fix that: Windows Security > Firewall & network protection > your active network, and untick")
        say('"Blocks all incoming connections, including those in the list of allowed apps".')
    if fixed:
        left = blocking_rules(port)
        say("Done. Try the T-Deck now." if not left else "A block is still there. Run this again and choose Yes when Windows asks.")
    elif here and not blocks and not all_blocked:
        say("No firewall rule explains it. Another security program or the router may be keeping devices apart")
        say('(often called "client isolation" or "device isolation").')


def save():
    setup.REPORT.parent.mkdir(exist_ok=True)
    setup.REPORT.write_text("\n".join(report) + "\n", encoding="utf-8")


def main():
    say("Checking why the T-Deck can't reach this PC.")
    save()                                   # so there is something to read even if this is cut short
    try:
        check()
    except setup.Stop as stop:
        say(f"\nSTOPPED: {stop}")
    except Exception as problem:
        say(f"\nSTOPPED: {type(problem).__name__}: {problem}")
    finally:
        save()
    print(f"\nSaved to {setup.REPORT}")
    input("Press Enter to close this window. ")


if __name__ == "__main__":
    main()
