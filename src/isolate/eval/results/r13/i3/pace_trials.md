# Pacing trials of the low-latency output (round 13 iteration 3)

`RIFFRIDER_AUDIO_PACE=<wait after the period's event, us>,<margin above one period, us>`; one `lat_ours.py` run each (16 real
key or wheel steps, loopback); "load" = the V0 script rendering with the app meanwhile, "burn" = 14 busy processes. Late =
top-ups that found the client buffer empty (a dropout); dropouts in the capture = runs of exact zeros / steps in the tone
(`glitch.py`).

| pacing | condition | onset / midpoint (median) | late top-ups | dropouts in the capture |
|---|---|---|---|---|
| wait 4 ms, margin 2 ms | quiet, 7 runs | 5.4-23.8 / 10.4-26.7 ms | 1 in 3 of 7 runs (latest timer wake 5-6 ms late) | not checked |
| wait 2 ms, margin 2 ms | quiet / during an eval run, 8 runs | 18.1-26.7 / 23.1-31.7 ms | 1 in 4 of 8 runs (timer wakes up to 27 ms late) | checked in the last 2 runs (during an eval run): 1 each (5-7 ms of silence) |
| wait 2 ms, margin 2 ms | burn / load, 3 runs | 8.8-22.7 / 13.8-27.7 ms | 0 | 0 |
| wait 0, margin 5 ms | burn / load, 3 runs | 24.4-31.9 / 26.7-35.1 ms | 0 | 0 |
| **wait 0, margin 2 ms (chosen)** | quiet, load, 10 complete runs | 9.0-21.2 / 14.0-26.2 ms (max onset 29.9) | 0 | 0 |

The loopback tool's own clock offset varies by about one 10 ms period between runs, so single-run medians of the same pacing
differ by up to ~10 ms; the dropouts, not those medians, decided against the wait.

Not counted above: one wait 0 / margin 2 ms run during the V0 script where the loopback capture itself broke (its timeline
jumped by ~600 ms and it recorded 17 steps within 0.5 s, the engine's period gap reached 65 ms) while the output reported no
late top-up and its buffer never held less than the margin: a stall of the whole Windows audio path, not of this output.
