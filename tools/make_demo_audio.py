"""Synthesize the original demo ambience; no samples or other inputs."""

import math
from pathlib import Path
import struct
import wave

ROOT = Path(__file__).resolve().parents[1]
RATE = 48000


def make(output, fundamental, beat):
    pcm = bytearray()
    for i in range(8 * RATE):
        t = i / RATE
        gate = max(0, min(1, t * 3, (8 - t) * 2))
        env = 0.6 + 0.4 * math.sin(math.tau * 0.42 * t)
        drone = sum(
            a * math.sin(math.tau * (f * t + 0.2 * math.sin(t)))
            for a, f in [(1, fundamental), (0.25, fundamental * 1.51), (0.08, fundamental * 3.02)]
        )
        pulse = 0.0
        for start in (beat, beat + 3.3):
            dt = t - start
            if 0 <= dt < 0.33:
                pulse += (
                    min(1, dt * 800)
                    * math.exp(-25 * dt)
                    * (math.sin(math.tau * 610 * dt) + 0.3 * math.sin(math.tau * 1630 * dt))
                )
        pcm.extend(struct.pack("<h", round(gate * (drone * env * 950 + pulse * 2300))))
    with wave.open(str(output), "wb") as fp:
        fp.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        fp.writeframes(pcm)


def main():
    out = ROOT / "data" / "audio"
    out.mkdir(parents=True, exist_ok=True)
    for item in [
        ("sleeper", 80, 1.6),
        ("clock", 99, 0.45),
        ("window", 124, 2.3),
        ("echo", 66, 1.2),
    ]:
        make(out / (item[0] + ".wav"), *item[1:])


if __name__ == "__main__":
    main()
