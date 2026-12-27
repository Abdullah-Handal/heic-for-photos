"""Compares setup.iss with native\\install.cmd and uninstall.cmd, without starting the setup: same registry values, all taken
away again, every DLL of native\\bin installed and removed. Usage: python check.py [setup.iss] (needs tools\\inno and native\\bin)"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
FOLDER = r"%LOCALAPPDATA%\Programs\HevcDecoder"


def commands(name, verb):
    """The registry commands of a .cmd file, with its variables filled in, as (key, {option: text})."""
    known, found = {}, []
    for line in (ROOT / "native" / name).read_text().splitlines():
        line = re.sub(r"%(\w+)%", lambda m: known.get(m[1].upper(), m[0]), line)
        if m := re.match(r'set "(\w+)=(.*)"', line):
            known[m[1].upper()] = m[2]
        for key, rest in re.findall(r'reg %s "([^"]+)"([^&|>]*)' % verb, line):
            found.append((key, {k: a or b for k, a, b in re.findall(r'/(\w+)(?: (?:"([^"]*)"|([^/\s]+)))?', rest)}))
    assert found, name
    return found


def row(key, name="", kind="none", data=""):
    return key.lower(), name.lower(), kind, data.replace(" ", "").lower() if kind == "binary" else data


def from_cmd():
    kinds = {"REG_SZ": "string", "REG_DWORD": "dword", "REG_BINARY": "binary"}
    return {row(k, o.get("v", ""), kinds[o.get("t", "REG_SZ")], o["d"]) if "d" in o else row(k)
            for k, o in commands("install.cmd", "add")}


def from_iss(text):
    def plain(s):
        return s.replace("{{", "{").replace("{app}", FOLDER).replace("{localappdata}", "%LOCALAPPDATA%")
    rows = set()
    for line in text.split("[Registry]")[1].split("[Code]")[0].splitlines():
        if line.startswith("Root:"):
            p = {k: plain(a or b) for k, a, b in re.findall(r'(\w+): (?:"([^"]*)"|(\S+?))(?:;|$)', line.strip())}
            rows.add(row(p["Root"] + "\\" + p["Subkey"], p.get("ValueName", ""), p.get("ValueType", "none"), p.get("ValueData", "")))
    assert FOLDER == plain(re.search(r"DefaultDirName=(.*)", text)[1].strip())
    return rows


def main(script):
    with tempfile.TemporaryDirectory() as d:
        full = Path(d, "full.iss")
        # /O- alone still empties the out folder: a finished setup file would be gone
        r = subprocess.run([ROOT / "tools/inno/ISCC.exe", "/Q", "/O-", f"/O{d}", f"/DDump={full}", script], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        text = full.read_text(encoding="utf-8-sig")
    a, b = from_cmd(), from_iss(text)
    assert a == b, "\n".join(["Different:"] + [f"only install.cmd: {x}" for x in sorted(a - b)] + [f"only setup.iss: {x}" for x in sorted(b - a)])

    consts = dict(re.findall(r"^  (\w+) = '(.*)';", text, re.M))
    whole = {"hkcu\\" + k.lower() for k in re.findall(r"RegDeleteKeyIncludingSubkeys\(HKCU, '([^']+)'\)", text)}
    single = {("hkcu\\" + consts[k].lower(), n.lower()) for k, n in re.findall(r"RegDeleteValue\(HKCU, (\w+), '([^']*)'\)", text)}
    left = [x for x in b if x[:2] not in single and not any((x[0] + "\\").startswith(k + "\\") for k in whole)]
    assert not left, f"stays after the uninstall: {left}"
    # uninstall.cmd deletes the whole .mov key, the setup its value and then the empty key
    gone = {k.lower() for k, _ in commands("uninstall.cmd", "delete")}
    assert gone == whole | {k for k, _ in single}, gone ^ (whole | {k for k, _ in single})

    dlls = {f.name for f in (ROOT / "native/bin").glob("*.dll")}
    for what, seen in (("installed", re.findall(r'^Source: "[^"]*\\([^"\\]+\.dll)"', text, re.M)), ("removed", re.findall(r"TakeAway\('([^']+\.dll)'\)", text))):
        assert dlls == set(seen), f"{what}: {dlls ^ set(seen)}"
    print(f"same {len(a)} registry entries, all taken away again, {len(dlls)} DLLs installed and removed")


main(sys.argv[1] if len(sys.argv) > 1 else HERE / "setup.iss")
