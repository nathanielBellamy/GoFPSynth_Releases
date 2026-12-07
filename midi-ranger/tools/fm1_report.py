#!/usr/bin/env python3
"""fm1_report.py - One Markdown report of an FM-1 CI run (plan/03), to hand over in one piece.

  host      the host job: unit tests + end-to-end results
  firmware  the firmware job: build result (errors with context), flash budget, ELF sections
            and symbols compared with stock FM1 Open (what midi-ranger adds / removes), the
            largest symbols, the end of the build log. Includes the host report if given.

The app image size is computed from the ELF the way FM1 Open's sdk/Build.ps1 does it (the sum
of the allocated non-NOBITS .text/.data/.ram0_data/.cache_ram_data sections), so it's known
even when Build.ps1 stops at a later check. Missing inputs are reported, never fatal: the
report must come out of a failed build too. Appends to $GITHUB_STEP_SUMMARY when set.
"""
import argparse
import os
import re
import struct
import subprocess
import sys

# sdk/Package.cs: what's left of the 1 MB flash for the app.
LIMIT = 0xFF000 - 536576 - 4096 - 32768 - 0x4000 - 0x120 - 383 - 64  # 453,921
MIN_HEAP = 49152  # sdk/Build.ps1: the runtime heap (_MALLOC_SIZE in the link map) must be at least this
IMAGE_SECTIONS = (".text", ".data", ".ram0_data", ".cache_ram_data")
ERROR_RE = re.compile(r"exception|error|throw|absent|missing|failed|undefined|cannot|not found|\bFAIL", re.I)
OK_RE = re.compile(r"checks passed|0 failures|tests passed|\bok\b", re.I)


def read(path):
    if not path:
        return None
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return None


def fence(text, lang=""):
    return f"```{lang}\n{text.rstrip()}\n```\n"


def fmt(n):
    return "?" if n is None else f"{n:,}"


def signed(n):
    return "?" if n is None else f"{n:+,}"


def elf_sections(path):
    """[(name, type, flags, size)] of an ELF32 little-endian file, or None."""
    try:
        with open(path, "rb") as f:
            b = f.read()
    except OSError:
        return None
    if b[:6] != b"\x7fELF\x01\x01":
        return None
    shoff, = struct.unpack_from("<I", b, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x2E)
    def hdr(i):
        return struct.unpack_from("<IIIIII", b, shoff + i * shentsize)  # name type flags addr off size
    _, _, _, _, stroff, strsize = hdr(shstrndx)
    out = []
    for i in range(shnum):
        name_off, typ, flags, _, _, size = hdr(i)
        end = b.index(b"\0", stroff + name_off)
        out.append((b[stroff + name_off:end].decode("ascii", "replace"), typ, flags, size))
    return out


def app_image(sections):
    if sections is None:
        return None
    return sum(s for n, t, fl, s in sections if fl & 2 and t != 8 and n in IMAGE_SECTIONS)


def alloc_sections(sections):
    """{name: (bytes, nobits)} for allocated sections."""
    return {n: (s, t == 8) for n, t, fl, s in (sections or []) if fl & 2 and s}


def symbols(nm, elf):
    """{name: (size, type)} (sizes of same-named symbols summed), or None."""
    if not nm or not os.path.exists(elf):
        return None
    try:
        out = subprocess.run([nm, "--print-size", "--size-sort", "--radix=d", elf],
                             capture_output=True, text=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"fm1_report: {nm} failed: {e}", file=sys.stderr)
        return None
    syms = {}
    for line in out.splitlines():
        f = line.split()
        if len(f) < 4:
            continue
        size, typ, name = int(f[1]), f[2], f[3]
        if not 0 < size < 1 << 24:  # linker markers (_stack...) get nonsense sizes
            continue
        old = syms.get(name, (0, typ))
        syms[name] = (old[0] + size, typ)
    return syms


def heap(map_path):
    m = re.search(r"0x([0-9a-fA-F]+)\s+_MALLOC_SIZE\s*=", read(map_path) or "")
    return int(m.group(1), 16) if m else None


def table(rows, head):
    if not rows:
        return "(none)\n"
    lines = ["| " + " | ".join(head) + " |", "|" + "---|" * len(head)]
    lines += ["| " + " | ".join(str(c) for c in r) + " |" for r in rows]
    return "\n".join(lines) + "\n"


def problems(log, context=3, cap=80):
    """Lines that look like errors, with context, from a log."""
    lines = log.splitlines()
    keep = set()
    for i, l in enumerate(lines):
        if ERROR_RE.search(l) and not OK_RE.search(l):
            keep.update(range(max(0, i - context), min(len(lines), i + context + 1)))
    out, last = [], -2
    for i in sorted(keep):
        if i != last + 1 and out:
            out.append("...")
        out.append(lines[i])
        last = i
    if len(out) > cap:
        out = out[:cap] + [f"... ({len(out) - cap} more lines)"]
    return "\n".join(out)


def tail(text, n):
    return "\n".join(text.splitlines()[-n:])


def run_info():
    sha = os.environ.get("GITHUB_SHA", "")
    try:
        subject = subprocess.run(["git", "log", "-1", "--format=%h %s"], capture_output=True, text=True).stdout.strip()
    except OSError:
        subject = sha[:7]
    url = ""
    if os.environ.get("GITHUB_RUN_ID"):
        url = f"{os.environ.get('GITHUB_SERVER_URL', 'https://github.com')}/{os.environ.get('GITHUB_REPOSITORY', '')}" \
              f"/actions/runs/{os.environ['GITHUB_RUN_ID']}"
    ref = os.environ.get("GITHUB_REF_NAME", "")
    return f"- commit: `{subject}`" + (f" ({ref})" if ref else "") + "\n" + (f"- run: {url}\n" if url else "")


# ---- host ------------------------------------------------------------------------------

def host_report(a):
    md = ["## Host job: tests\n"]
    for title, path, outcome in (("Unit tests (core + FM-1 UI)", a.ctest_log, a.ctest_outcome),
                                 ("End to end (FM1 Open's engine)", a.e2e_log, a.e2e_outcome)):
        log = read(path) if path else None
        md.append(f"### {title}: {outcome or ('no log' if log is None else 'ran')}\n")
        if log is None:
            continue
        summary = [l for l in log.splitlines() if re.search(r"tests passed|tests failed|checks, \d+ failures|^\s*FAIL|Failed", l)]
        if summary:
            md.append(fence("\n".join(summary[-30:])))
        if outcome and outcome != "success":
            p = problems(log)
            if p:
                md.append("Problems (with context):\n\n" + fence(p))
            md.append("<details><summary>End of the log</summary>\n\n" + fence(tail(log, 60)) + "</details>\n")
    return "\n".join(md)


# ---- firmware --------------------------------------------------------------------------

def firmware_report(a):
    md = ["## Firmware job\n"]
    build, base = read(a.build_log), read(a.baseline_log)
    md.append(f"- build: **{a.build_outcome or '?'}**, baseline (stock FM1 Open): {a.baseline_outcome or '?'}\n")

    if build is None:
        md.append("No build log.\n")
    elif a.build_outcome != "success":
        p = problems(build)
        md.append("### Build problems (with context)\n\n" + (fence(p) if p else "(no error lines found; see the end of the log)\n"))
    if base is not None and a.baseline_outcome not in (None, "", "success"):
        md.append("### Baseline problems\n\n" + fence(problems(base) or tail(base, 30)))

    ours_s, stock_s = elf_sections(a.elf), elf_sections(a.stock_elf)
    ours, stock = app_image(ours_s), app_image(stock_s)
    md.append("### Flash budget\n")
    md.append("App image = allocated non-NOBITS .text/.data/.ram0_data/.cache_ram_data, from the ELF "
              "(like Build.ps1, also when it stopped at a later check).\n")
    rows = [("limit (Package.cs)", fmt(LIMIT), "", ""),
            ("stock FM1 Open", fmt(stock), signed(None if stock is None else LIMIT - stock), ""),
            ("with midi-ranger", fmt(ours), signed(None if ours is None else LIMIT - ours),
             signed(None if ours is None or stock is None else ours - stock))]
    md.append(table(rows, ["", "bytes", "free", "vs stock"]))
    if ours is not None:
        md.append(f"\n**{'FITS' if ours <= LIMIT else 'OVER by ' + fmt(ours - LIMIT) + ' bytes'}**\n")
    if ours_s is None:
        md.append(f"\n(no ELF at `{a.elf}`)\n")
    h, hs = heap(a.map), heap(a.stock_map)
    md.append(f"\nRAM: runtime heap {fmt(h)} bytes (stock {fmt(hs)}; Build.ps1 needs at least {fmt(MIN_HEAP)})"
              + ("" if h is None else " **OK**" if h >= MIN_HEAP else " **TOO SMALL**") + "\n")

    if ours_s or stock_s:
        so, ss = alloc_sections(ours_s), alloc_sections(stock_s)
        rows = []
        for n in sorted(set(so) | set(ss)):
            o, s = so.get(n, (None, None)), ss.get(n, (None, None))
            nobits = o[1] if o[1] is not None else s[1]
            rows.append((n, "RAM only" if nobits else "flash", fmt(s[0]), fmt(o[0]),
                         signed(None if o[0] is None or s[0] is None else o[0] - s[0])))
        md.append("\n### Sections\n\n" + table(rows, ["section", "kind", "stock", "ours", "diff"]))

    syms, stock_syms = symbols(a.nm, a.elf), symbols(a.nm, a.stock_elf)
    if syms is not None and stock_syms is not None:
        added, removed = [], []
        for n, (sz, t) in syms.items():
            d = sz - stock_syms.get(n, (0, t))[0]
            if d > 0:
                added.append((d, t, n, "new" if n not in stock_syms else f"grew from {stock_syms[n][0]}"))
        for n, (sz, t) in stock_syms.items():
            d = sz - syms.get(n, (0, t))[0]
            if d > 0:
                removed.append((d, t, n, "gone" if n not in syms else f"shrank to {syms[n][0]}"))
        added.sort(reverse=True)
        removed.sort(reverse=True)
        def flash(rows):  # b/B = BSS (RAM only)
            return sum(r[0] for r in rows if r[1] not in "bB")
        md.append(f"\n### Symbols vs stock\n\nAdded or grown: {len(added)} symbols, {fmt(flash(added))} bytes "
                  f"outside BSS; removed or shrunk: {len(removed)}, {fmt(flash(removed))} bytes outside BSS. "
                  "(Types: t/T text, n/N SRAM code, d/D data, b/B BSS = RAM only. LTO inlines static "
                  "functions into their callers.)\n")
        md.append(f"\n#### Added / grown (largest {a.top})\n\n" +
                  table([(r[0], r[1], f"`{r[2]}`", r[3]) for r in added[:a.top]], ["bytes", "type", "name", ""]))
        md.append(f"\n#### Removed / shrunk (largest {a.top // 2})\n\n" +
                  table([(r[0], r[1], f"`{r[2]}`", r[3]) for r in removed[:a.top // 2]], ["bytes", "type", "name", ""]))
    if syms is not None:
        big = sorted(((sz, t, n) for n, (sz, t) in syms.items()), reverse=True)[:a.top]
        md.append(f"\n### Largest {a.top} symbols in the image\n\n" +
                  table([(s, t, f"`{n}`") for s, t, n in big], ["bytes", "type", "name"]))
    elif a.nm:
        md.append(f"\n(no symbols: `{a.nm}` on `{a.elf}`)\n")

    if build is not None:
        md.append("\n<details><summary>End of the build log</summary>\n\n" + fence(tail(build, 40)) + "</details>\n")
    return "\n".join(md)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("job", choices=["host", "firmware"])
    ap.add_argument("--out", required=True)
    ap.add_argument("--ctest-log"), ap.add_argument("--ctest-outcome")
    ap.add_argument("--e2e-log"), ap.add_argument("--e2e-outcome")
    ap.add_argument("--build-log"), ap.add_argument("--build-outcome")
    ap.add_argument("--baseline-log"), ap.add_argument("--baseline-outcome")
    ap.add_argument("--elf", default=""), ap.add_argument("--stock-elf", default="")
    ap.add_argument("--map"), ap.add_argument("--stock-map")
    ap.add_argument("--nm", help="llvm-nm of the toolchain")
    ap.add_argument("--host-report", help="the host job's report, included first")
    ap.add_argument("--top", type=int, default=80)
    a = ap.parse_args()

    md = ["# midi-ranger FM-1 CI report\n", run_info()]
    if a.job == "host":
        md.append(host_report(a))
    else:
        host = read(a.host_report) if a.host_report else None
        if host:
            md.append(host[host.find("## Host"):] if "## Host" in host else host)  # its section only
        md.append(firmware_report(a))
    text = "\n".join(md)
    with open(a.out, "w", encoding="utf-8") as f:
        f.write(text)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write(text)
    print(text)


if __name__ == "__main__":
    main()
