#!/usr/bin/env python3
"""Get an FM-1 firmware build from CI ready to flash.

    tools/fm1_flash_prep.py https://github.com/nathanielBellamy/midi-ranger/actions/runs/<id>
    tools/fm1_flash_prep.py <id> [--no-open] [--dest DIR]

Checks that the fm1 run is green, downloads its `midi-ranger-fm1` artifact (the updater page
with the firmware built in, the .fwsc, the sources), verifies SHA256SUMS, shows the run's flash
budget, then opens the workbench page in Google Chrome (or prints the command, --no-open).
All that's left: connect the FM-1, Device update -> Connect device -> Start update.

Needs the GitHub CLI (`gh`), logged in. See docs/fm1-install.md for the full guide.
"""
import argparse
import hashlib
import json
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

DEFAULT_REPO = "nathanielBellamy/midi-ranger"
ARTIFACT = "midi-ranger-fm1"
REPORT = "fm1-report"
CHROME = "Google Chrome"


def die(msg):
    sys.exit(f"error: {msg}")


def gh(*args, capture=True):
    try:
        r = subprocess.run(["gh", *args], capture_output=capture, text=True)
    except FileNotFoundError:
        die("the GitHub CLI `gh` isn't installed (brew install gh, then gh auth login)")
    if r.returncode:
        die(f"gh {' '.join(args)} failed:\n{(r.stderr or '').strip()}")
    return r.stdout


def parse_run(ref):
    """A run URL or a bare run id -> (owner/repo, run id)."""
    m = re.match(r"https?://github\.com/([^/]+/[^/]+)/actions/runs/(\d+)", ref.strip())
    if m:
        return m.group(1), m.group(2)
    if ref.strip().isdigit():
        return DEFAULT_REPO, ref.strip()
    die(f"not a GitHub Actions run URL or id: {ref}")


def verify_sums(folder):
    sums = folder / "SHA256SUMS"
    if not sums.is_file():
        die(f"{sums} is missing: the artifact is incomplete")
    for line in sums.read_text().splitlines():
        if not line.strip():
            continue
        digest, name = line.split(None, 1)
        f = folder / name.lstrip("*")
        if not f.is_file():
            die(f"{f.name} is listed in SHA256SUMS but missing")
        if hashlib.sha256(f.read_bytes()).hexdigest() != digest.lower():
            die(f"checksum mismatch: {f.name} (download again)")
        print(f"  ok  {f.name}")


def flash_budget(repo, run_id, folder):
    """The report's flash budget lines, or None when the report isn't there."""
    rep = folder / "report"
    if rep.exists():
        shutil.rmtree(rep)
    r = subprocess.run(["gh", "run", "download", run_id, "-R", repo, "-n", REPORT, "-D", str(rep)],
                       capture_output=True, text=True)
    md = next(rep.glob("*.md"), None) if r.returncode == 0 else None
    if not md:
        return None
    text = md.read_text()
    row = re.search(r"^\| with midi-ranger \|.*$", text, re.M)
    verdict = re.search(r"^\*\*(FITS|[A-Z ]+)\*\*", text, re.M)
    return (row.group(0) if row else "?"), (verdict.group(1) if verdict else "?")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("run", help="fm1 workflow run URL (or run id)")
    ap.add_argument("--dest", type=Path,
                    help="download folder (default ~/Downloads/midi-ranger-fm1/<run id>)")
    ap.add_argument("--no-open", action="store_true", help="only print the command that opens Chrome")
    a = ap.parse_args()

    repo, run_id = parse_run(a.run)
    info = json.loads(gh("run", "view", run_id, "-R", repo,
                         "--json", "status,conclusion,workflowName,headSha,headBranch,displayTitle"))
    sha = info["headSha"][:7]
    print(f"run {run_id}: {info['workflowName']} on {info['headBranch']} @ {sha} "
          f"\"{info['displayTitle']}\" -> {info['status']}/{info['conclusion'] or '-'}")
    if info["workflowName"] != "fm1":
        die("that run isn't from the fm1 workflow")
    if info["status"] != "completed" or info["conclusion"] != "success":
        die("the run isn't green (yet): only flash builds that passed")

    dest = (a.dest or Path.home() / "Downloads" / "midi-ranger-fm1" / run_id).expanduser()
    fw = dest / "firmware"
    if fw.exists():
        shutil.rmtree(fw)  # a fresh copy: never mix files from two downloads
    fw.mkdir(parents=True)
    print(f"downloading {ARTIFACT} -> {fw}")
    gh("run", "download", run_id, "-R", repo, "-n", ARTIFACT, "-D", str(fw))
    verify_sums(fw)

    pages = sorted(fw.glob("*-workbench.html"))
    if len(pages) != 1:
        die(f"expected one *-workbench.html in the artifact, found {len(pages)}")
    page = pages[0]
    if sha not in page.name:
        die(f"{page.name} doesn't match the run's commit {sha}")

    budget = flash_budget(repo, run_id, dest)
    if budget:
        row, verdict = budget
        print(f"flash: {row}  -> {verdict}")
        if verdict != "FITS":
            die("the report doesn't say FITS: don't flash this build")
    else:
        print("flash: no fm1-report artifact (couldn't check the budget)")

    cmd = ["open", "-a", CHROME, str(page)]
    print(f"""
Ready: {page}
  .fwsc (M-UPGRADE / backup): {next(fw.glob('*.fwsc'), '-')}

Before flashing: back up what you want to keep (docs/fm1-install.md, step 2); close other MIDI
apps and updater tabs. Then in the page: Device update -> connect the FM-1 (USB data cable,
power on) -> tick the backup box -> Connect device (allow MIDI/SysEx) -> Start update.
Keep USB and power connected until it says complete.

  {' '.join(shlex.quote(c) for c in cmd)}
""")
    if not a.no_open:
        if sys.platform != "darwin":
            die("opening Chrome is macOS-only here: open the page above in Chrome yourself")
        subprocess.run(cmd, check=True)
        print(f"opened in {CHROME}")


if __name__ == "__main__":
    main()
