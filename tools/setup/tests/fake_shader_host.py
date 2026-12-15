"""A stand-in for des_host's `--shaders GAME EBOOT` pass (test_android.py): writes the stamp and some .spv files into
PS3_SHADER_CACHE, prints progress lines and notes its run in FAKE_HOST_LOG (last, the names of the RSX_, DES_ and
PS3_ knobs it got). FAKE_HOST_MODE: ok, ignore (the stamp's clamp number stays 0, a host without the knob) or fail
(exit 3)."""
import os
import sys
from pathlib import Path

clamp = os.environ.get("RSX_SPV_FETCH_CLAMP", "?")
mode = os.environ.get("FAKE_HOST_MODE", "ok")
cache = Path(os.environ["PS3_SHADER_CACHE"])
knobs = ",".join(sorted(k.upper() for k in os.environ if k.upper().startswith(("RSX_", "DES_", "PS3_"))))
with open(os.environ["FAKE_HOST_LOG"], "a", encoding="utf-8") as f:
    f.write(f"{clamp} {os.environ.get('RSX_BACKEND')} {os.environ.get('RSX_VF_LEAN')} {sys.argv[1:]} {knobs}\n")
print("shaders 0 2", flush=True)
if mode == "fail":
    sys.exit(3)
(cache / "gpu" / "spv").mkdir(parents=True, exist_ok=True)
for i in range(2):
    (cache / "gpu" / "spv" / f"c{clamp}_{i}.spv").write_bytes(b"spv" + bytes([i]))
    print(f"shaders {i + 1} 2", flush=True)
e3 = 5 if clamp == "1" and mode != "ignore" else 0
(cache / "gpu" / "precompile_spv.stamp").write_text(f"v1 edits=1.2.{e3}\n", encoding="utf-8")
print("shaders done 2 0 0 1", flush=True)
