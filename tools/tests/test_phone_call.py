"""Check a simulator replay of the first safe-house call with PhoneDiag and DiagLog enabled.

Answer once with empty hands and leave the buttons released until the next objective.
Run this script with one or more fc2vr.log paths from that scenario.
"""
import argparse
from datetime import datetime, timedelta
from pathlib import Path
import re


PHONE = re.compile(r"phone: local handset equipped=(\d) ringing=(\d) playing=(\d)")


def check_call(path):
    picked = playing = last_line = put_away = None
    basis = False
    last_press = None
    for line in path.read_text(errors="replace").splitlines():
        if not line.startswith("[") or "]" not in line:
            continue
        if picked and put_away is None:
            if "controls: map button (" in line:
                raise ValueError("a second answer-button press occurred during the call")
            if "hands: map / phone away" in line or "climb: weapon put away" in line:
                raise ValueError("the holster reclaimed the still-equipped phone")
            if "tracked wrist basis left=1 right=1" in line and "phone=1" in line:
                basis = True
        elif "controls: map button (" in line:
            last_press = datetime.strptime(line[1:line.index("]")], "%H:%M:%S.%f")

        match = PHONE.search(line)
        if not match:
            continue
        stamp = datetime.strptime(line[1:line.index("]")], "%H:%M:%S.%f")
        equipped, ringing, speaking = map(int, match.groups())
        if equipped and ringing and picked is None:
            if last_press is None or (stamp-last_press) % timedelta(days=1) > timedelta(seconds=1):
                raise ValueError("the handset did not follow the answer-button input")
            picked = stamp
        elif picked and equipped and speaking:
            playing = stamp
        elif playing and equipped and not speaking:
            last_line = stamp
        elif picked and not equipped:
            put_away = stamp
            break
    if None in (picked, playing, last_line, put_away) or not basis:
        raise ValueError("missing pickup, tracked wrists, native dialogue finish, or handset release")
    spoken = (last_line - playing) % timedelta(days=1)
    if spoken <= timedelta(seconds=8):
        raise ValueError(f"native dialogue ended too early ({spoken.total_seconds():.2f} s)")
    return spoken.total_seconds(), ((put_away - picked) % timedelta(days=1)).total_seconds()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+")
    for log in parser.parse_args().logs:
        try:
            spoken, held = check_call(log)
        except ValueError as error:
            parser.exit(1, f"{log}: {error}\n")
        print(f"{log}: native dialogue {spoken:.2f} s, handset {held:.2f} s")
