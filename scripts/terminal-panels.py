#!/usr/bin/env python3
"""Generate a progressively-revealed terminal panel for the demo video.

The final demo video has three panels: the two phones side by side on top and
a terminal panel underneath showing the C bridge's output. The bridge log is
a static file by the time the video is composited, so the panel cannot show a
"live" terminal. Instead this helper:

  1. splits the bridge log into the banner/header and one block per
     ``[sensor]`` reading,
  2. writes one text file per reveal state ("panel-NNN.txt") into --out-dir,
  3. emits an ffmpeg ``drawtext`` chain (one drawtext per state, gated by
     ``enable=between(t, start, end)``) that plays those states back in step
     with the bridge run.

Usage (see scripts/record-demo.sh, section 7):

  python3 scripts/terminal-panels.py \
    --log recordings/logs-.../bridge.log \
    --out-dir recordings/logs-.../term \
    --fontfile C:/Windows/Fonts/consola.ttf \
    --offset 12.0 --interval 3 --total 30.5

Writes out-dir/drawtext.txt containing the complete -vf chain.

Timing model (all times are seconds into the panel video):
  0 .. offset      : "waiting" state (the bridge has not started yet)
  offset           : header state (the bridge banner)
  offset + k*I     : header + sensor blocks 1..k (k >= 1)
  end of video     : the last state persists to --total
"""

import argparse
import os
import sys


def ff_path(path: str) -> str:
    """Escape a Windows path for use inside an ffmpeg filter argument.

    ffmpeg's filter parser treats ':' as an option separator and needs
    forward slashes; the drive colon must be escaped (C\\:/Users/...).
    """
    return path.replace("\\", "/").replace(":", "\\:")


def sanitize(text: str) -> str:
    """Make a text file safe for drawtext's text expansion ('%' -> '%%')."""
    return text.replace("%", "%%")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--log", required=True, help="bridge log file")
    ap.add_argument("--out-dir", required=True, help="directory for panel .txt files")
    ap.add_argument("--fontfile", required=True, help="monospace font (consola.ttf)")
    ap.add_argument("--offset", type=float, required=True,
                    help="seconds into the video when the bridge started")
    ap.add_argument("--interval", type=float, default=5.0,
                    help="bridge sensor interval in seconds")
    ap.add_argument("--total", type=float, required=True,
                    help="total panel duration in seconds")
    ap.add_argument("--max-lines", type=int, default=19,
                    help="lines that fit on the panel")
    ap.add_argument("--fontsize", type=int, default=18)
    args = ap.parse_args()

    if args.total <= 0:
        print("ERROR: --total must be positive", file=sys.stderr)
        return 1

    os.makedirs(args.out_dir, exist_ok=True)
    for f in os.listdir(args.out_dir):
        if f.startswith("panel-") and f.endswith(".txt"):
            os.remove(os.path.join(args.out_dir, f))

    # ------------------------------------------------------------------ parse
    header_lines = []
    blocks = []
    current_block = None
    with open(args.log, "r", encoding="utf-8", errors="replace") as fh:
        for line in fh.read().replace("\r\n", "\n").replace("\r", "\n").split("\n"):
            if "[sensor]" in line:
                if current_block is not None:
                    blocks.append(current_block)
                current_block = []
            if current_block is not None:
                current_block.append(line)
            else:
                header_lines.append(line)
    if current_block is not None:
        blocks.append(current_block)
    while header_lines and header_lines[-1].strip() == "":
        header_lines.pop()

    if args.offset < 0:
        # Bridge started before the recording (should not happen with the
        # reordered script); clamp so the reveal windows stay valid.
        args.offset = 0.0

    # ------------------------------------------------------------------ panels
    # State = (reveal_time, text). State 0 is the pre-bridge "waiting" text.
    states = []

    waiting_text = (
        "$ docker run qnx-mesh-bridge  (simulated QNX patient monitor)\n"
        "\n"
        "(bridge starting over USB...)\n"
    )
    states.append((0.0, waiting_text))

    header_text = sanitize("\n".join(header_lines[: args.max_lines]) + "\n")
    states.append((max(0.2, args.offset), header_text))

    for k, block in enumerate(blocks):
        # The bridge prints sensor block k at k*interval into its run.
        # Show the tail of the output the way a terminal does: the header
        # scrolls away instead of filling the panel and leaving it static.
        lines = list(header_lines)
        keep = list(blocks[: k + 1])
        # Only keep as many trailing blocks as fit.
        while keep and len(lines) + sum(len(b) for b in keep) > args.max_lines:
            keep.pop(0)
        for b in keep:
            lines.extend(b)
        text = "\n".join(lines[-args.max_lines:])
        states.append((args.offset + k * args.interval, sanitize(text + "\n")))

    # ------------------------------------------------------------------ write
    chain = []
    for i, (t0, text) in enumerate(states):
        path = os.path.join(args.out_dir, "panel-%03d.txt" % i)
        # NOTE: a trailing blank line ("\n\n" at EOF) makes ffmpeg drawtext
        # silently render NOTHING for the whole file (observed with ffmpeg
        # 9.1 Gyan build) — always end with exactly one newline after a
        # non-empty line.
        with open(path, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text.rstrip("\n") + "\n")
        # Boundaries: each state shows until the next state begins; the last
        # one runs to the end of the video.
        if i + 1 < len(states):
            t1 = states[i + 1][0]
        else:
            t1 = args.total
        if t1 <= t0:
            continue  # zero/negative window (e.g. log shorter than video)
        chain.append(
            "drawtext=fontfile='{font}':textfile='{txt}'"
            ":x=24:y=16:fontsize={fs}:fontcolor=0x7ee787:line_spacing=6"
            ":enable='between(t,{a:.2f},{b:.2f})'".format(
                font=ff_path(args.fontfile),
                txt=ff_path(path),
                fs=args.fontsize,
                a=t0,
                b=t1,
            )
        )

    if not chain:
        print("ERROR: no drawtext states generated", file=sys.stderr)
        return 1

    with open(os.path.join(args.out_dir, "drawtext.txt"), "w", encoding="utf-8",
              newline="\n") as fh:
        fh.write(",".join(chain))

    print("terminal-panels: %d states from %s" % (len(states), args.log))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
