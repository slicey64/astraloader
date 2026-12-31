#!/usr/bin/env python3
"""Adds VideoEye.mod to a pack that is there already. pack_video_eye.py BASE OUT   (folders under ~/a7iii-mods/experimental; OUT must not exist)"""
import hashlib, io, json, re, shutil, sys, tarfile
from pathlib import Path
M = Path(__file__).resolve().parent
sys.path.insert(0, str(M.parents[1]))
import build_custom_pack as bcp  # noqa: E402
E, MOD, LOG = Path.home() / "a7iii-mods/experimental", "VideoEye.mod", "video_eye.log"
base, name = sys.argv[1:3]
B, out, V = E / base, E / name, name.replace("_", "-")
sha = lambda b: hashlib.sha256(b).hexdigest()
old, new = (B / "MLV2.TAR").read_bytes(), (M / "build" / MOD).read_bytes()
with tarfile.open(fileobj=io.BytesIO(old)) as t:
    e = [(m.name, t.extractfile(m).read(), m.mode) for m in t.getmembers()]
assert sha(bcp.pack_ustar(e)) == sha(old) and MOD not in [x[0] for x in e] and b"lab loader: 48 mods" in e[2][1] and len(e) - 3 < 48
shutil.copytree(B, out)
(out / MOD).write_bytes(new)
info = bcp.verify_smod_v2(out / MOD)
tar = bcp.pack_ustar(e + [(MOD, new, 0o644)])
lib0 = (B / "libJit.so").read_bytes()
assert lib0.count(sha(old).encode()) == 1
lib = lib0.replace(sha(old).encode(), sha(tar).encode())
run, mark = (B / "run_a7m3_ram_test.py").read_text(), '    "/tmp_bt/mods/sixk_2430.log",\n'
for a, b in ((sha(old), sha(tar)), (sha(lib0), sha(lib)), (f"        {len(old)},", f"        {len(tar)},"), (mark, mark + f'    "/tmp_bt/mods/{LOG}",\n')):
    assert run.count(a) == 1, a
    run = run.replace(a, b)
man = json.loads((B / "manifest.json").read_text())
ov, man["version"] = man["version"], V
man["files"].update({"MLV2.TAR": {"bytes": len(tar), "sha256": sha(tar)}, "libJit.so": {"bytes": len(lib), "sha256": sha(lib)},
                     MOD: {"display_name": info["display_name"], "bytes": len(new), "sha256": sha(new)}})
bi = (B / "BUILD_INFO.txt").read_text()
bi = bi.replace(sha(old), sha(tar)).replace(sha(lib0), sha(lib)).replace(f"MLV2.TAR  {len(old)} B", f"MLV2.TAR  {len(tar)} B").replace(ov + ":", V + ":", 1)
bi = bi.rstrip("\n") + f"\n\n{V} = the pack {base}, every file of its MLV2.TAR unchanged, plus {MOD} (this build: simulation and virtual camera only):\n" \
    f"  {MOD:20s} {info['display_name']:18s} {len(new):7d} B  {sha(new)[:16]}  hooks []\n"
made = (("MLV2.TAR", tar), ("libJit.so", lib), ("manifest.json", (json.dumps(man, indent=2) + "\n").encode()), ("run_a7m3_ram_test.py", run.encode()), ("BUILD_INFO.txt", bi.encode()))
for n, b in made:
    (out / n).write_bytes(b)
(out / "SHA256SUMS").write_text("".join(f"{sha(b)}  {n}\n" for n, b in made))
d = out / "src/video_eye"
d.mkdir()
for x in M.iterdir():
    if x.is_file() and x.suffix in (".c", ".S", ".py", ".md"):
        shutil.copy(x, d)
if not (out / "src/cinema_common").exists():
    shutil.copytree(M.parent / "cinema_common", out / "src/cinema_common", ignore=shutil.ignore_patterns("__pycache__", "build"))
s = (B / "load.sh").read_text()
assert s.count(f"experimental/{base}") == 1
(out / "load.sh").write_text(re.sub(r"Loads this pack \(([^)]*)\)", r"Loads this pack (\1, and Video Eye AF)", s.replace(f"experimental/{base}", f"experimental/{name}"), count=1))
menu = sorted((v["display_name"] for k, v in man["files"].items() if k.endswith(".mod")), key=str.lower)
i = menu.index(info["display_name"])
(out / "README.md").write_text((M / "README.md").read_text().replace("experimental/video_eye_1/", f"experimental/{name}/").replace("page PAGE", f"page {i // 6 + 1}").replace("line LINE", f"line {i % 6 + 1}"))
with tarfile.open(out / "MLV2.TAR") as t:
    g = [(m.name, t.extractfile(m).read()) for m in t.getmembers()]
assert g[:-1] == [(n, b) for n, b, _ in e] and g[-1] == (MOD, new)
print(name, "mods", len(g) - 3, "| old files unchanged | menu page", i // 6 + 1, "line", i % 6 + 1, "| tar", len(old), "->", len(tar), "| menu end", menu[-5:])
