# Round 12: every Isolate control of 451666d and where it is now

Each pressed once through its own handler in a fresh run (private settings and cache, --exit-after); `works` = the effect shows in the report.

| 451666d control | round 12 place and name | exercised with | works |
|---|---|---|---|
| Fit to the solo | Refine > SHAPE THE BOX > Fit the band to the solo | `--isolate-click Fit the band to the solo --isolate-fit auto` | yes |
| Note range | Refine > SHAPE THE BOX > Lowest to highest note | `--isolate-fit auto --isolate-click Lowest to highest note` | yes |
| Played notes | Refine > SHAPE THE BOX > Only the played notes | `--isolate-fit auto --isolate-click Only the played notes` | yes |
| Solo range (preset) | Refine > SHAPE THE BOX > Solo range | `--isolate-click Solo range` | yes |
| Chord range (preset) | Refine > SHAPE THE BOX > Chord range | `--isolate-click Chord range` | yes |
| Bass (preset) | Refine > SHAPE THE BOX > Bass range | `--isolate-click Bass range` | yes |
| Vocals (preset) | Refine > SHAPE THE BOX > Vocal range | `--isolate-click Vocal range` | yes |
| Low / High (Hz fields) | Refine > SHAPE THE BOX > Low / High | `--isolate-keys high,right` | yes |
| Snap to notes | Refine > SHAPE THE BOX > Snap edges to notes | `--isolate-click Snap edges to notes` | yes |
| Rest slider | Refine > SOUND > Rest of the band | `--isolate-click Rest of the band` | yes |
| Mute | Refine > SOUND > Mute it | `--isolate-click Mute it` | yes |
| Fuller tone | Refine > SOUND > Fuller tone: add an octave around the box | `--isolate-click Fuller tone` | yes |
| Keep harmonics | Refine > SOUND > Overtones: add the notes' overtones | `--isolate-click Overtones` | yes |
| Narrow by stereo position | Refine > SOUND > Narrow by left / right position | `--isolate-click Solo range,Narrow by left / right position` | yes |
| Guitar from its stem | Refine > SOUND > Guitar from its separated stem (with the stems) | `--isolate-map --isolate-click Guitar from its separated stem` | yes |
| Hear removed | Refine > LISTEN AND VIEW > Hear what the box removes | `--isolate-click Hear what the box removes` | yes |
| Louder here | Refine > LISTEN AND VIEW > Mark louder sounds | `--isolate-click Mark louder sounds` | yes |
| Bigger map | Refine > LISTEN AND VIEW > Bigger map | `--isolate-click Bigger map` | yes |
| On | Refine > LISTEN AND VIEW > Isolate on | `--isolate-map --isolate-click Isolate on` | yes |
| Map / Spectrum | Refine > LISTEN AND VIEW > Map / Spectrum | `--isolate-click Map / Spectrum` | yes |
| Separate stems (card / stem row / chip) | status card: Separate stems (the one control; no model: opens the Stems tab) | `--isolate-separate` | yes |
| Step back (callout / Backspace) | status card: Step back (also Backspace, and the widening callout's) | `--isolate-spot 1 --isolate-map-drag 300@-0.6>2500@0.6! --isolate-card-step-back` | yes |
| Step back in the stem state (Backspace) | status card: Step back | `--isolate-map-drag 250@-0.6>2500@0.6 --isolate-card-step-back` | yes |
| Keep wider (callout) | the map's widening callout: Keep wider (unchanged) | `--isolate-spot 1 --isolate-map-widen 12 --isolate-keep-wider` | yes |
| Close (x) | header: close (x) (unchanged) | `--isolate-panel closed` | yes |
| Presets, Hz (card link) | removed: the presets and Hz fields are always in Refine | `--isolate-refine click` | yes |
| map keys (1 2 3, arrows, Tab, Backspace) | the map (unchanged) | `--isolate-map-keys 1,tab,right,backspace` | yes |
