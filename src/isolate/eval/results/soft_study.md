# The offline study behind round 10 (copied from the round's scratch study)

`soft_study.py` and `soft_study2.py` (this folder) scored, with the TRUE stems through a static model of the filter's
mask (sqrt-Hann 2048 / 512, the rest at -40 dB), what limits round 9's single box. Output: `soft_study_run.txt`.

- The single box's SHAPE is not the limit: the best box keeping -6 dB passes +8 dB / -6 dB on 9 of 13 eval excerpts and
  17 of 29 dev windows (`boxor`).
- The guitar estimate from the mix alone is: a soft mask from the app's built-in share passes 1 of 13 / 1 of 29; with the
  perfect share 13 of 13 / 29 of 29 (`irm`); letting a listener pick among the top 3-5 boxes does not help (0 of 29 dev).
- With the app's own separated guitar stem as the share (`soft_study2.py` part b; `stem_choice.py` here re-measures it on
  the app's stems): a soft mask gives about +13.5 dB guitar over the rest keeping -1.9 dB, 13 of 13. Round 10 builds on
  this (`../../IsolateFilter.h`, `stem_eval.md`).

Round 10's own measurements: `stem_eval.md` (S1, S2, S3 and references), `stem_states.md` (layout and words in every
state), `stem_n2.json` (the separation control with real mouse input), `stem_parts_study.json` (the stem view's part
constants), `isocheck-r10/` (bit identity, clicks, drags, real-time bench, library and focus checks).
