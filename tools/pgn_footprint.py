#!/usr/bin/env python3
"""PGN footprint: a read-only photograph of every PGN trace on this computer.

Task 82 "Un seul Horizon". Run it before and after a test or a release, then
compare the two photographs:

    py -3 tools/pgn_footprint.py snapshot before.json
    ... install, run, close Horizon ...
    py -3 tools/pgn_footprint.py snapshot after.json
    py -3 tools/pgn_footprint.py diff before.json after.json

What it records: PGN folders (size, file count, first two levels), the
HKCU\\Software\\PGN registry tree (value names, types and lengths only),
firewall rules, scheduled tasks, Run keys, Startup-folder entries, services and
running processes whose name or program path mentions PGN; on Linux the XDG
folders, autostart entries, systemd user units and processes.

It never changes anything and never opens a file: folders are measured with
stat() only, so wallet files, keys and cookies are never read. Registry values
are summarised (type, length, SHA-256 prefix), not copied.
"""
from __future__ import annotations

import argparse
import datetime as _dt
import hashlib
import json
import os
import platform
import subprocess
import sys
from pathlib import Path

SCHEMA = "pgn-footprint-1"
NEEDLES = ("pgn", "prime gap", "prime-gap", "horizon-engine", "horizon-updater", "horizon-cpu")


def mentions_pgn(*texts: object) -> bool:
    for text in texts:
        if text is None:
            continue
        lowered = str(text).casefold()
        if any(needle in lowered for needle in NEEDLES):
            return True
    return False


# ---------------------------------------------------------------- folders
def measure(folder: Path, depth: int = 2) -> dict:
    """Size and file count of a folder tree, using lstat only (no file is opened)."""
    total = files = folders = links = 0
    children: dict[str, dict] = {}
    stack = [(folder, 0)]
    errors = 0
    while stack:
        current, level = stack.pop()
        try:
            entries = list(os.scandir(current))
        except OSError:
            errors += 1
            continue
        for entry in entries:
            try:
                info = entry.stat(follow_symlinks=False)
            except OSError:
                errors += 1
                continue
            is_link = entry.is_symlink() or (hasattr(entry, "is_junction") and entry.is_junction())
            relative = Path(entry.path).relative_to(folder).as_posix()
            if is_link:
                links += 1
                if level < depth:
                    children[relative] = {"kind": "link"}
                continue
            if entry.is_dir(follow_symlinks=False):
                folders += 1
                if level < depth:
                    children[relative] = {"kind": "folder"}
                stack.append((Path(entry.path), level + 1))
            else:
                files += 1
                total += info.st_size
                if level < depth:
                    children[relative] = {"kind": "file", "bytes": info.st_size}
    # Folder sizes for the first two levels, computed from the file sizes.
    if children:
        sizes: dict[str, list[int]] = {k: [0, 0] for k, v in children.items() if v["kind"] == "folder"}
        if sizes:
            for root, _dirs, names in os.walk(folder, followlinks=False):
                relative_root = Path(root).relative_to(folder).as_posix()
                owners = [key for key in sizes if relative_root == key or relative_root.startswith(key + "/")]
                if not owners:
                    continue
                for name in names:
                    try:
                        size = os.lstat(os.path.join(root, name)).st_size
                    except OSError:
                        continue
                    for key in owners:
                        sizes[key][0] += size
                        sizes[key][1] += 1
            for key, (size, count) in sizes.items():
                children[key].update(bytes=size, files=count)
    return {"bytes": total, "files": files, "folders": folders, "links": links,
            "unreadable": errors, "children": dict(sorted(children.items()))}


def candidate_folders() -> list[Path]:
    home = Path.home()
    found: list[Path] = []
    if os.name == "nt":
        bases = [os.environ.get("LOCALAPPDATA"), os.environ.get("APPDATA"),
                 os.environ.get("TEMP"), str(home / "Downloads"), str(home / "Desktop"),
                 os.environ.get("ProgramData"), os.environ.get("ProgramFiles"),
                 os.environ.get("ProgramFiles(x86)")]
        start_menu = Path(os.environ.get("APPDATA", "")) / "Microsoft/Windows/Start Menu/Programs"
        bases.append(str(start_menu))
    else:
        data = Path(os.environ.get("XDG_DATA_HOME") or home / ".local/share")
        config = Path(os.environ.get("XDG_CONFIG_HOME") or home / ".config")
        cache = Path(os.environ.get("XDG_CACHE_HOME") or home / ".cache")
        state = Path(os.environ.get("XDG_STATE_HOME") or home / ".local/state")
        bases = [str(data), str(config), str(cache), str(state), str(home), str(home / "Downloads"),
                 "/tmp", str(data / "applications")]
    for base in bases:
        if not base:
            continue
        root = Path(base)
        try:
            entries = list(os.scandir(root))
        except OSError:
            continue
        for entry in entries:
            if mentions_pgn(entry.name) or entry.name.casefold().startswith("pgn"):
                found.append(Path(entry.path))
    return sorted(set(found), key=lambda p: str(p).casefold())


def folders_section() -> list[dict]:
    rows = []
    for path in candidate_folders():
        row = {"path": str(path)}
        try:
            info = os.lstat(path)
            row["modified_utc"] = _dt.datetime.fromtimestamp(info.st_mtime, _dt.timezone.utc).isoformat(timespec="seconds")
        except OSError:
            pass
        if path.is_dir() and not path.is_symlink():
            row.update(kind="folder", **measure(path))
        else:
            row.update(kind="file" if path.is_file() else "other",
                       bytes=os.lstat(path).st_size if path.exists() else 0)
        rows.append(row)
    return rows


# ---------------------------------------------------------------- Windows
def powershell_json(script: str) -> list:
    try:
        completed = subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
             script + " | ConvertTo-Json -Depth 4 -Compress"],
            capture_output=True, text=True, timeout=180, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    except (OSError, subprocess.TimeoutExpired) as error:
        return [{"error": str(error)}]
    text = completed.stdout.strip()
    if not text:
        return [] if completed.returncode == 0 else [{"error": completed.stderr.strip()[:400]}]
    try:
        value = json.loads(text)
    except ValueError:
        return [{"error": "unparsable output", "sample": text[:200]}]
    return value if isinstance(value, list) else [value]


def registry_section() -> list[dict]:
    import winreg  # type: ignore

    rows: list[dict] = []

    def walk(hive, hive_name: str, path: str, depth: int = 0) -> None:
        try:
            key = winreg.OpenKey(hive, path, 0, winreg.KEY_READ)
        except OSError:
            return
        with key:
            values = []
            index = 0
            while True:
                try:
                    name, data, kind = winreg.EnumValue(key, index)
                except OSError:
                    break
                index += 1
                raw = repr(data).encode("utf-8", "replace")
                values.append({"name": name, "type": kind, "length": len(raw),
                               "sha256_12": hashlib.sha256(raw).hexdigest()[:12]})
            rows.append({"key": f"{hive_name}\\{path}", "values": sorted(values, key=lambda v: v["name"])})
            subkeys = []
            index = 0
            while True:
                try:
                    subkeys.append(winreg.EnumKey(key, index))
                except OSError:
                    break
                index += 1
        if depth < 8:
            for sub in subkeys:
                walk(hive, hive_name, path + "\\" + sub, depth + 1)

    roots = []
    for hive, hive_name in ((winreg.HKEY_CURRENT_USER, "HKCU"), (winreg.HKEY_LOCAL_MACHINE, "HKLM")):
        try:
            with winreg.OpenKey(hive, "Software", 0, winreg.KEY_READ) as software:
                index = 0
                while True:
                    try:
                        name = winreg.EnumKey(software, index)
                    except OSError:
                        break
                    index += 1
                    if mentions_pgn(name):
                        roots.append((hive, hive_name, "Software\\" + name))
        except OSError:
            continue
    for hive, hive_name, path in roots:
        walk(hive, hive_name, path)
    return rows


def run_keys_section() -> list[dict]:
    import winreg  # type: ignore

    rows = []
    places = [(winreg.HKEY_CURRENT_USER, "HKCU", r"Software\Microsoft\Windows\CurrentVersion\Run"),
              (winreg.HKEY_CURRENT_USER, "HKCU", r"Software\Microsoft\Windows\CurrentVersion\RunOnce"),
              (winreg.HKEY_LOCAL_MACHINE, "HKLM", r"Software\Microsoft\Windows\CurrentVersion\Run"),
              (winreg.HKEY_LOCAL_MACHINE, "HKLM", r"Software\Microsoft\Windows\CurrentVersion\RunOnce"),
              (winreg.HKEY_LOCAL_MACHINE, "HKLM", r"Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Run")]
    for hive, hive_name, path in places:
        try:
            key = winreg.OpenKey(hive, path, 0, winreg.KEY_READ)
        except OSError:
            continue
        with key:
            index = 0
            while True:
                try:
                    name, data, _kind = winreg.EnumValue(key, index)
                except OSError:
                    break
                index += 1
                if mentions_pgn(name, data):
                    rows.append({"key": f"{hive_name}\\{path}", "name": name, "command": str(data)})
    startup_folders = [Path(os.environ.get("APPDATA", "")) / "Microsoft/Windows/Start Menu/Programs/Startup",
                       Path(os.environ.get("ProgramData", "")) / "Microsoft/Windows/Start Menu/Programs/Startup"]
    for folder in startup_folders:
        try:
            for entry in os.scandir(folder):
                if mentions_pgn(entry.name):
                    rows.append({"startup_folder": str(folder), "name": entry.name})
        except OSError:
            continue
    return rows


def windows_sections() -> dict:
    # One CIM query for all application filters, then only the matching rules:
    # asking each rule for its filter takes minutes on a PC with many rules.
    firewall = powershell_json(
        "$seen = @{}; "
        "$byProgram = Get-NetFirewallApplicationFilter -ErrorAction SilentlyContinue | "
        "Where-Object { $_.Program -match 'pgn|prime.?gap|horizon' } | ForEach-Object { "
        "$p = $_.Program; $_ | Get-NetFirewallRule -ErrorAction SilentlyContinue | ForEach-Object { "
        "$seen[$_.Name] = 1; [pscustomobject]@{name=$_.Name; display=$_.DisplayName; direction=[string]$_.Direction; "
        "action=[string]$_.Action; enabled=[string]$_.Enabled; profile=[string]$_.Profile; program=$p} } }; "
        "$byName = Get-NetFirewallRule -ErrorAction SilentlyContinue | "
        "Where-Object { ($_.DisplayName -match 'pgn|prime.?gap|horizon') -and -not $seen.ContainsKey($_.Name) } | "
        "ForEach-Object { [pscustomobject]@{name=$_.Name; display=$_.DisplayName; direction=[string]$_.Direction; "
        "action=[string]$_.Action; enabled=[string]$_.Enabled; profile=[string]$_.Profile; program=''} }; "
        "@($byProgram) + @($byName)")
    tasks = powershell_json(
        "Get-ScheduledTask -ErrorAction SilentlyContinue | ForEach-Object { "
        "$a = ($_.Actions | ForEach-Object { ($_.Execute + ' ' + $_.Arguments).Trim() }) -join ' | '; "
        "if (($_.TaskName -match 'pgn|prime.?gap|horizon') -or ($a -match 'pgn|prime.?gap|horizon')) { "
        "[pscustomobject]@{path=$_.TaskPath + $_.TaskName; state=[string]$_.State; action=$a; "
        "triggers=(($_.Triggers | ForEach-Object { $_.CimClass.CimClassName }) -join ',')} } }")
    services = powershell_json(
        "Get-CimInstance Win32_Service -ErrorAction SilentlyContinue | "
        "Where-Object { ($_.Name -match 'pgn|prime.?gap|horizon') -or ($_.DisplayName -match 'pgn|prime.?gap|horizon') "
        "-or ($_.PathName -match 'pgn|prime.?gap|horizon') } | "
        "Select-Object Name,DisplayName,State,StartMode,PathName")
    processes = powershell_json(
        "Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | "
        "Where-Object { ($_.Name -match 'pgn|prime.?gap|horizon') -or ($_.ExecutablePath -match '\\\\PGN|pgn-|horizon') } | "
        "Select-Object ProcessId,ParentProcessId,Name,ExecutablePath")
    return {"registry": registry_section(), "firewall_rules": firewall, "scheduled_tasks": tasks,
            "autostart": run_keys_section(), "services": services, "processes": processes}


# ---------------------------------------------------------------- Linux
def linux_sections() -> dict:
    home = Path.home()
    config = Path(os.environ.get("XDG_CONFIG_HOME") or home / ".config")
    autostart = []
    for folder in (config / "autostart", Path("/etc/xdg/autostart")):
        try:
            for entry in os.scandir(folder):
                if mentions_pgn(entry.name):
                    autostart.append({"path": entry.path})
        except OSError:
            continue
    units = []
    for folder in (config / "systemd/user", Path("/etc/systemd/system"), Path("/etc/systemd/user")):
        try:
            for root, _dirs, names in os.walk(folder):
                units += [{"path": os.path.join(root, n)} for n in names if mentions_pgn(n)]
        except OSError:
            continue
    processes = []
    for entry in Path("/proc").glob("[0-9]*"):
        try:
            name = (entry / "comm").read_text().strip()
            exe = os.readlink(entry / "exe") if (entry / "exe").exists() else ""
        except OSError:
            continue
        if mentions_pgn(name, exe):
            processes.append({"ProcessId": int(entry.name), "Name": name, "ExecutablePath": exe})
    crontab = []
    try:
        completed = subprocess.run(["crontab", "-l"], capture_output=True, text=True, timeout=10)
        crontab = [line for line in completed.stdout.splitlines() if mentions_pgn(line)]
    except (OSError, subprocess.TimeoutExpired):
        pass
    return {"autostart": autostart, "systemd_units": units, "crontab": crontab, "processes": processes}


# ---------------------------------------------------------------- snapshot / diff
def snapshot() -> dict:
    result = {"schema": SCHEMA, "taken_utc": _dt.datetime.now(_dt.timezone.utc).isoformat(timespec="seconds"),
              "host": platform.node(), "platform": platform.platform(), "folders": folders_section()}
    result.update(windows_sections() if os.name == "nt" else linux_sections())
    return result


def identity(section: str, row: dict) -> str:
    keys = {"folders": ("path",), "registry": ("key",), "firewall_rules": ("name",),
            "scheduled_tasks": ("path",), "autostart": ("key", "name", "startup_folder", "path"),
            "services": ("Name",), "processes": ("Name", "ExecutablePath"),
            "systemd_units": ("path",)}.get(section)
    if keys:
        return " | ".join(str(row.get(k, "")) for k in keys if k in row)
    return json.dumps(row, sort_keys=True)


def diff(before: dict, after: dict) -> dict:
    report: dict[str, dict] = {}
    for section in sorted(set(before) | set(after)):
        old, new = before.get(section), after.get(section)
        if not isinstance(old, list) and not isinstance(new, list):
            continue
        old_rows = {identity(section, r) if isinstance(r, dict) else str(r): r for r in old or []}
        new_rows = {identity(section, r) if isinstance(r, dict) else str(r): r for r in new or []}
        added = sorted(set(new_rows) - set(old_rows))
        removed = sorted(set(old_rows) - set(new_rows))
        changed = []
        for key in sorted(set(old_rows) & set(new_rows)):
            a, b = old_rows[key], new_rows[key]
            if section == "folders":
                if (a.get("bytes"), a.get("files")) != (b.get("bytes"), b.get("files")):
                    changed.append({"path": key, "bytes": [a.get("bytes"), b.get("bytes")],
                                    "files": [a.get("files"), b.get("files")]})
            elif section == "processes":
                continue  # PIDs change all the time; presence is what matters.
            elif a != b:
                changed.append({"id": key})
        if added or removed or changed:
            report[section] = {"added": added, "removed": removed, "changed": changed}
    return report


def print_diff(report: dict) -> None:
    if not report:
        print("No difference in PGN traces.")
        return
    for section, rows in report.items():
        print(f"[{section}]")
        for item in rows["added"]:
            print(f"  + {item}")
        for item in rows["removed"]:
            print(f"  - {item}")
        for item in rows["changed"]:
            print(f"  ~ {json.dumps(item, ensure_ascii=False)}")


def summary(data: dict) -> str:
    folders = data.get("folders", [])
    total = sum(row.get("bytes", 0) for row in folders)
    parts = [f"{len(folders)} folders ({total / 1e6:.0f} MB)"]
    for section in ("registry", "firewall_rules", "scheduled_tasks", "autostart", "services", "processes",
                    "systemd_units"):
        if section in data:
            parts.append(f"{len(data[section])} {section.replace('_', ' ')}")
    return ", ".join(parts)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    take = commands.add_parser("snapshot", help="photograph PGN traces into a JSON file")
    take.add_argument("output", type=Path)
    compare = commands.add_parser("diff", help="compare two photographs")
    compare.add_argument("before", type=Path)
    compare.add_argument("after", type=Path)
    compare.add_argument("--json", action="store_true", help="print the difference as JSON")
    args = parser.parse_args(argv)
    if args.command == "snapshot":
        data = snapshot()
        args.output.parent.mkdir(parents=True, exist_ok=True)
        temporary = args.output.with_name(args.output.name + ".tmp")
        temporary.write_text(json.dumps(data, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
        os.replace(temporary, args.output)
        print(f"{args.output}: {summary(data)}")
        return 0
    before = json.loads(args.before.read_text(encoding="utf-8"))
    after = json.loads(args.after.read_text(encoding="utf-8"))
    for name, data in (("before", before), ("after", after)):
        if data.get("schema") != SCHEMA:
            print(f"{name}: not a {SCHEMA} snapshot", file=sys.stderr)
            return 2
    report = diff(before, after)
    if args.json:
        print(json.dumps(report, indent=1, ensure_ascii=False))
    else:
        print_diff(report)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
