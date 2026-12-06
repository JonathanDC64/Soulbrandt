"""Stands in for tools/setup/run_setup.py in tests/dlss_jobs_check.cpp: the `dlss` and `dlssg` jobs' protocol and run lock
(des_setup.pipeline.lock, the same one the real jobs take, so a second job at the same time fails with "Setup is already
running."), without the downloads. It holds the lock for a moment, then ends ok; `--licence` gives a licence file.
The check names tools/setup in DES_JOBS_CHECK_TOOLS, and each run adds a line to <data>/jobs.log."""
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, os.environ["DES_JOBS_CHECK_TOOLS"])

from des_setup import pipeline, protocol  # noqa: E402


def main(argv):
    job = argv[0]                      # dlss or dlssg
    data = Path(argv[argv.index("--data") + 1])
    emit = protocol.Emitter()
    held = pipeline.lock(data / "setup" / "run.lock")
    if held is None:
        emit.setup()
        emit.error("busy", "-", "Setup is already running.")
        emit.done("failed")
        return 1
    try:
        emit.setup()
        emit.plan([job])
        emit.step(job, "start")
        with open(data / "jobs.log", "a", encoding="utf-8") as log:
            log.write(f"start {job} {time.time():.3f}\n")
        time.sleep(float(os.environ.get("DES_JOBS_CHECK_SECONDS", "1.0")))
        if "--licence" in argv:
            licence = data / f"{job}-licence.txt"
            licence.write_text("licence text", encoding="utf-8")
            emit.file("licence", str(licence))
        with open(data / "jobs.log", "a", encoding="utf-8") as log:
            log.write(f"end {job} {time.time():.3f}\n")
        emit.step(job, "done")
        emit.done("ok")
        return 0
    finally:
        held.close()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
