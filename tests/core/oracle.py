# SPDX-License-Identifier: GPL-3.0-only
"""Compare the native core with an independent model built on Python fractions."""

import random
import subprocess
import sys
from copy import deepcopy
from fractions import Fraction as F


def text(value):
    value = F(value)
    return f"{value.numerator}/{value.denominator}"


class Rejected(Exception):
    pass


class Model:
    def __init__(self, rate, hz):
        self.rate, self.hz, self.next = rate, hz, 1
        self.assets, self.tracks, self.clips = {}, [], []
        self.past, self.future = [], []

    def new(self):
        self.next += 1
        return self.next - 1

    def order(self):
        return sorted(self.clips, key=lambda c: (self.tracks.index(c["track"]), c["start"]))

    def group(self, wanted):
        clip = next((c for c in self.order() if c["id"] == wanted), None)
        if clip is None:
            raise Rejected("unknown-clip")
        return [c for c in self.order() if c is clip or (clip["link"] and c["link"] == clip["link"])]

    def head(self, clip, delta):
        if not clip["reverse"]:
            clip["in"] += delta / self.rate * clip["speed"]
        clip["start"] += delta

    def tail(self, clip, delta):
        if clip["reverse"]:
            clip["in"] -= delta / self.rate * clip["speed"]
        clip["end"] += delta

    def verify(self):
        for clip in self.clips:
            low, high = self.assets[clip["asset"]]
            if clip["start"] < 0 or clip["end"] <= clip["start"]:
                raise Rejected
            if clip["in"] < low or clip["in"] + (clip["end"] - clip["start"]) / self.rate * clip["speed"] > high:
                raise Rejected
        for a, b in zip(self.order(), self.order()[1:]):
            if a["track"] == b["track"] and b["start"] < a["end"]:
                raise Rejected

    def run(self, verb, *args):
        if verb in ("undo", "redo"):
            source, target = (self.past, self.future) if verb == "undo" else (self.future, self.past)
            if not source:
                return False
            target.append(self.clips)
            self.clips = source.pop()
            return True
        before, counter = deepcopy(self.clips), self.next
        try:
            getattr(self, verb)(*args)
            self.verify()
        except Rejected:
            self.clips, self.next = before, counter
            return False
        self.past.append(before)
        self.future.clear()
        return True

    def insert(self, clips):
        for clip in clips:
            self.clips.append({**clip, "id": self.new()})

    def remove(self, wanted):
        gone = [c["id"] for c in self.group(wanted)]
        self.clips = [c for c in self.clips if c["id"] not in gone]

    def close(self, wanted):
        gone = self.group(wanted)
        named = next(c for c in gone if c["id"] == wanted)
        self.remove(wanted)
        first = [c for c in self.clips for g in gone if c["track"] == g["track"] and c["start"] >= g["end"]]
        self.back(first, named["end"] - named["start"])

    def gap(self, track, at):
        inside = [c for c in self.clips if c["track"] == track and c["start"] <= at < c["end"]]
        first = [c for c in self.clips if c["track"] == track and c["start"] > at]
        if at < 0 or inside or not first:
            raise Rejected
        start = max([c["end"] for c in self.clips if c["track"] == track and c["end"] <= at], default=0)
        if self.back(first, min(c["start"] for c in first) - start) == 0:
            raise Rejected

    def back(self, first, length):
        links = {c["link"] for c in first if c["link"]}
        moved = [c for c in self.clips if c in first or c["link"] in links]
        for done in range(length):  # one frame at a time, until something is in the way
            for clip in moved:
                clip["start"] -= 1
                clip["end"] -= 1
            try:
                self.verify()
            except Rejected:
                for clip in moved:
                    clip["start"] += 1
                    clip["end"] += 1
                return done
        return length

    def move(self, wanted, delta):
        for clip in self.group(wanted):
            clip["start"] += delta
            clip["end"] += delta

    def trim_head(self, wanted, delta):
        for clip in self.group(wanted):
            self.head(clip, delta)

    def trim_tail(self, wanted, delta):
        for clip in self.group(wanted):
            self.tail(clip, delta)

    def slip(self, wanted, delta):
        for clip in self.group(wanted):
            clip["in"] += delta

    def speed(self, wanted, speed, direction):
        members = self.group(wanted)
        named = next(c for c in members if c["id"] == wanted)
        old = {c["id"]: dict(c) for c in members}
        first, last, was = named["start"], named["end"], named["speed"]
        turn = named["reverse"] != (direction == "reverse")

        def place(frame):  # where an old position goes
            if turn:
                frame = first + last - frame
            return first + F(frame - first) * was / speed

        for clip in members:
            a, b = sorted((place(clip["start"]), place(clip["end"])))
            clip["start"], clip["end"] = -(-a // 1), b // 1
            clip["reverse"] ^= turn
            clip["speed"] *= speed / was
            # The source moment at the lowest used position, from the exact one.
            skipped = b - clip["end"] if clip["reverse"] else clip["start"] - a
            clip["in"] += skipped / self.rate * clip["speed"]
        pairs = [(c, m) for c in self.clips if c["id"] not in old for m in members
                 if c["track"] == m["track"] and c["start"] >= old[m["id"]]["end"]]
        links = {c["link"] for c, _ in pairs if c["link"]}
        moved = [c for c in self.clips if c["id"] not in old and (any(c is p for p, _ in pairs) or c["link"] in links)]
        while any(c["start"] < m["end"] for c, m in pairs):  # one frame at a time
            for clip in moved:
                clip["start"] += 1
                clip["end"] += 1

    def split(self, wanted, at):
        members = self.group(wanted)
        if not any(c["id"] == wanted and c["start"] < at < c["end"] for c in members):
            raise Rejected
        link = self.new() if members[0]["link"] else 0
        for clip in members:
            if clip["start"] < at < clip["end"]:
                right = {**clip, "id": self.new(), "link": link}
                self.tail(clip, at - clip["end"])
                self.head(right, at - right["start"])
                self.clips.append(right)
            elif clip["start"] >= at:
                clip["link"] = link

    def roll(self, wanted, delta):
        members = self.group(wanted)
        following = []
        for clip in members:
            near = [c for c in self.clips if c["track"] == clip["track"] and c["start"] == clip["end"]]
            if not near or near[0] in members:
                raise Rejected
            following += near
        for clip in following:
            if any(all(c is not f for f in following) for c in self.group(clip["id"])):
                raise Rejected
        for clip in members:
            self.tail(clip, delta)
        for clip in following:
            self.head(clip, delta)

    def dump(self):
        return [f"clip {c['track']} {c['id']} {c['link']} {c['asset']} {c['start']} {c['end']} {text(c['in'])} "
                f"{text(c['speed'])} {'reverse' if c['reverse'] else 'forward'}" for c in self.order()] + ["end"]

    def boundary(self, frame):
        return (2 * frame * self.hz / self.rate + 1) // 2

    def plan(self, start, end):
        lines = []
        for frame in range(start, end):
            line = f"frame {frame} {self.boundary(frame)} {self.boundary(frame + 1)}"
            for clip in self.order():  # video tracks are created first
                if clip["start"] <= frame < clip["end"]:
                    step = clip["speed"] / self.rate
                    offset = clip["end"] - 1 - frame if clip["reverse"] else frame - clip["start"]
                    low = clip["in"] + offset * step
                    line += f" {clip['id']}@{text(low)}:{text(low + step)}"
            lines.append(line)
        return lines + ["end"]


def scenario(seed):
    """Random edits, returned as runner input and the output the model predicts."""
    rng = random.Random(seed)
    rate = rng.choice([F(24), F(25), F(30000, 1001), F(60000, 1001)])
    model = Model(rate, rng.choice([44100, 48000, 96000]))
    script, expected = [f"sequence {text(rate)} {model.hz}"], ["ok"]
    accepted = 0
    for low, high in ((F(-1, 3), F(40)), (F(0), F(25))):
        number = model.new()
        model.assets[number] = (low, high)
        script.append(f"asset {text(low)} {text(high)}")
        expected.append(str(number))
    for kind in ("video", "video", "audio"):
        model.tracks.append(model.new())
        script.append(f"track {kind}")
        expected.append(str(model.tracks[-1]))
    for step in range(120):
        ids = [c["id"] for c in model.clips]
        verb = rng.choice(["insert"] * 3 + ["move", "split", "split", "trim_head", "trim_tail", "roll", "roll", "slip",
                                            "remove", "close", "gap", "speed", "speed", "undo", "undo", "redo"])
        if verb == "insert" or not ids:
            verb = "insert"
            link = model.new()
            script.append("link")
            expected.append(str(link))
            ends = [c["end"] for c in model.clips]
            start = rng.choice(ends + [rng.randrange(400)])
            shared = {"asset": rng.choice(list(model.assets)), "start": start, "end": start + rng.randrange(1, 60),
                      "in": F(rng.randrange(0, 60), rng.choice([1, 3, 7])),
                      "speed": rng.choice([F(1), F(1), F(1, 2), F(3, 2), F(2)]), "reverse": rng.random() < .3}
            args = ([{**shared, "track": t, "link": link} for t in rng.sample(model.tracks, rng.choice([1, 2, 3]))],)
            line = "insert " + " ; ".join(
                f"{c['track']} {c['asset']} {c['start']} {c['end']} {text(c['in'])} {text(c['speed'])} "
                f"{'reverse' if c['reverse'] else 'forward'} {c['link']}" for c in args[0])
        elif verb in ("undo", "redo"):
            args, line = (), verb
        elif verb == "gap":
            args = (rng.choice(model.tracks), rng.randrange(-1, 450))
            line = f"gap {args[0]} {args[1]}"
        else:
            target = rng.choice(ids)
            clip = next(c for c in model.clips if c["id"] == target)
            args = {"remove": (), "close": (), "slip": (F(rng.randrange(-9, 10), 7),),
                    "split": (rng.randrange(clip["start"], clip["end"] + 1),),
                    "speed": (rng.choice([F(1), F(1, 2), F(3, 2), F(2), F(7, 3)]), rng.choice(["forward", "forward", "reverse"]))}.get(verb, (rng.randrange(-12, 13),))
            args = (target, *args)
            name = {"trim_head": "head", "trim_tail": "tail"}.get(verb, verb)
            line = " ".join([name, str(target), *(text(a) if isinstance(a, F) else str(a) for a in args[1:])])
        ok = model.run(verb, *args)
        accepted += ok
        script += [line, "dump"]
        expected += ["ok" if ok else "error", *model.dump()]
    script.append("plan 0 500")
    expected += model.plan(0, 500)
    return script, expected, accepted


def main():
    script, expected, accepted = [], [], 0
    for seed in range(60):
        lines, answers, count = scenario(seed)
        script += lines
        expected += answers
        accepted += count
    rng = random.Random(1)
    for _ in range(5000):
        frame, rate, hz = rng.randrange(2**40), F(rng.randrange(1, 10**6), rng.randrange(1, 10**4)), rng.randrange(1, 192001)
        script.append(f"boundary {frame} {text(rate)} {hz}")
        expected.append(str((2 * frame * hz / rate + 1) // 2))
    run = subprocess.run([sys.argv[1]], input="\n".join(script) + "\n", capture_output=True, text=True, timeout=100)
    if run.returncode:
        sys.exit(run.stderr)
    actual = run.stdout.splitlines()
    # Accepted edits also list dirty ranges, which the native tests cover.
    shorten = [line.split()[0] if line.startswith(("ok", "error")) else line for line in actual]
    for number, (want, got) in enumerate(zip(expected, shorten), 1):
        if want != got:
            sys.exit(f"output line {number}\n  model:  {want}\n  native: {got}")
    if len(expected) != len(actual):
        sys.exit(f"{len(actual)} lines, expected {len(expected)}")
    if not 2000 < accepted < 7000:
        sys.exit(f"The scenarios no longer mix accepted and rejected edits: {accepted}")
    print(f"{accepted} accepted and {60 * 120 - accepted} rejected edits, 30000 planned frames, 5000 boundaries")


if __name__ == "__main__":
    main()
