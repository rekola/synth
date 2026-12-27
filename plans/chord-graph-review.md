# Chord graph musical-model review

Baseline: `e9d1210a325f3f7a678b352ddd3c50aab09b191f`, C tonic, 53-EDO, exact ratio collections unchanged. Foundation changes are a separate commit. This review concerns an exploratory symmetric affinity, not a directional theory of resolution.

## What the graph represents

`ChordMovement::chordsOffered` gathers the first Alto completion for each available degree, then its alternative completions up to four notes. A node is a chord interpretation and can have several preferred degrees (or none). The old node key was just its gamut-index set: chord interpretations that happened to have identical pitches were collapsed. The old movement score was `0.4*kept/max_width + 0.3*max(0,1-mean_cents/200) + 0.3*root_affinity`; root affinity used log2 of ratio numerator times denominator, with fourth and fifth as the unit. It was symmetric and had neither contextual function nor direction. The graph shows each node's two best edges and a maximum-strength connecting forest, so many plausible direct transitions are omitted. Display weights were min/max scaled within the current graph. Cellui's spring layout attracts along those retained weighted edges and repels nodes in the plane; neither direct score nor shortest-path length is guaranteed to match pixels. Changing alternatives changes layout constraints. The revised model retains an explicit root/top and direction in the node key; the pitch class set alone is not sufficient.

Keyboard entry uses Tenor (unshifted) or wider chord (shifted), potentially with bass and borrowing, whereas the node is the preferred Alto. Click/space audition is the graph's actual chord, now sounding the exact selected correction. Comparing what the G key plays with the graph's G label may thus compare two entirely different chords. The initial voicing is upward from the root or downward from the top; subsequent click auditions use minimum motion octave-class assignment. This is not a fixed pianist's voicing. The foundation commit corrects live event tuning; old graph preview could be equal tempered even when the node had exact ratios.

## Why F and G are not necessarily close

Otonal C: F is `4/3 5/3 1/1 7/6` (F harmonic seventh). Without borrowing G is C major seventh, `1/1 5/4 3/2 15/8`, not a harmonic seventh on G. With borrowing it is G subharmonic 7sus2, `3/2 12/7 1/1 4/3`. A pure G harmonic seventh would need `21/16`, absent from the current gamut. It would indeed be a transposition of F harmonic seventh down a 9/8 whole tone, and the roots would be two fifths apart. Do not invent that chord in this gamut. With the actual chords, motion G–F is not equivalent to parallel harmonic sevenths. C–G and C–F go through C's harmonic seventh, and contact with a similarly shaped F major seventh alternative also matters.

The corpus below records scores and actual graph edges for the complete selected examples. Every row is symmetric: reversing a transition gives the same values. C→G→F→C thus uses the three corresponding pair scores, not an added functional progression score. The G–F relationship improves numerically but is still not selected as a direct edge, even with a preferred-degree backbone. No claim is made that G and F now appear adjacent. A graph restricted to preferred nodes (with optional alternatives), an explicit Tenor/Alto visualization choice, or degree-to-degree affinity aggregating actual candidate chords would be larger interaction changes; decide which musical object the user wants before implementing one.

## Revised metric

Each component ranges from zero to one:

- **Exact retention**: intersection of rational pitch classes divided by the greater chord cardinality (0.10). A shared tempered key is not enough.
- **Voice leading** (0.50): global minimum total circular distance, allowing extra voices to merge/split and including their nearest distance in the optimization. Among equal totals minimize the largest movement. Smoothness is `exp(-0.5*(mean/200 + largest/400))`. This replaces the abrupt 200-cent cutoff and helps good no-common-tone moves. Maximum movement complements mean; larger/unequal sets are compared explicitly.
- **Root/top lattice** (0.25): remove powers of two from the reduced exact root interval, then `height=log2(odd(n)*odd(d))`; affinity is `min(1,log2(3)/height)` (unison is 1). A fifth or fourth scores 1, two fifths 0.5. This measures a local interval, not complexity of either pitch relative to the tonic. Reciprocal intervals agree.
- **Structure** (0.15): Jaccard overlap of exact intervals from the root/top oriented along the chord's own harmonic direction, excluding unison. Mirrored harmonic/subharmonic structures agree. Not a claim that identical chords must form the best progression.

These are provisional, interpretable defaults. Voice movement is half the score; retention is only a complementary bonus. Root and structure together contribute 0.40, useful for parallel chords without common tones. A 0.10 change in any component changes the score by its weight times 0.10; no fit was made to F/G. Lowering mean/maximum characteristic distances favors narrow movement and makes all moderate moves less strong; raising them gives structure/root more influence. The corpus includes changes beyond F/G and a no-common-tone same-structure example F–D. The relative score is not calibrated to listeners and does not encode destination stability, tension, tonic-relative function, or asymmetry. Those need musical evidence independent of geometry. No 12-EDO approximation table or degree-specific exception.

The model keeps absolute score as the layout edge weight (no unrelated min/max rescaling), adds the same top-two/connecting-tree rule among preferred nodes to keep alternatives from monopolizing the visual network, and displays mean, largest, common tones and affinity. Exact root/top and correct voicing pairing are used for audition. The current example increases graph edges from 31 to 43 (borrowing off); readability and visual proximity must be checked interactively. Deterministic ordering and transposition invariance are checked at the model level, not pixel coordinates.

## Reproducible corpus

Tables were generated by enumerating `chordsOffered` and `bestMovements(nodes, 2)` for each context and selected degree. Every name below is the actual interpretation; the degree-to-node mapping includes the exact ratios. Old and new computations use the same selected chord sets in these examples. Old score contributions are `0.4*kept/4`, `0.3*(1-mean/200)` (clamp 0), `0.3*old root`; new contributions are `0.1*kept/4`, `0.5*smooth`, `0.25*root`, `0.15*structure`. Ratios are normalized pitch classes, not an absolute register; a consistent audition can use the graph's chosen instrument, default dynamics, and successive node selection. To reproduce the actual C–G–F–C progression, play the preferred nodes for those degrees in order, not the unshifted Tenor keys. No subjective listening study or interactive layout evaluation was conducted here.

### otonal borrowed=0

Before: `otonal borrowed=0 nodes=24 edges=31`; after: `otonal borrowed=0 nodes=25 edges=43`.

- C = C harmonic seventh: 1/1 5/4 3/2 7/4
- F = F harmonic seventh: 4/3 5/3 1/1 7/6
- G = C major seventh: 1/1 5/4 3/2 15/8
- D = D subharmonic seventh: 9/8 9/7 3/2 9/5
- F♯↑ = F♯↑ 7♯9: 7/5 49/30 7/4 49/40
- D♯ = D♯ harmonic seventh: 7/6 35/24 7/4 49/48
- E = F major seventh: 4/3 5/3 1/1 5/4

| Chords (unordered) | Kept | Old mean / root | Old score / edge | New mean / max | New root | Structure | Smooth | New score / edge |
|---|---:|---|---|---|---:|---:|---:|---|
| C harmonic seventh ↔ F harmonic seventh | 1 | 101.955 / 1.000 | 0.547 / no | 101.955 / 203.910 | 1.000 | 1.000 | 0.601 | 0.725 / yes |
| C harmonic seventh ↔ C major seventh | 3 | 29.861 / 1.000 | 0.855 / yes | 29.861 / 119.443 | 1.000 | 0.500 | 0.799 | 0.800 / yes |
| C harmonic seventh ↔ D subharmonic seventh | 1 | 75.363 / 0.419 | 0.413 / no | 75.363 / 203.910 | 0.500 | 1.000 | 0.642 | 0.621 / no |
| C harmonic seventh ↔ F♯↑ 7♯9 | 1 | 126.259 / 0.504 | 0.362 / no | 126.259 / 231.174 | 0.309 | 0.500 | 0.546 | 0.450 / no |
| C harmonic seventh ↔ D♯ harmonic seventh | 1 | 50.977 / 0.479 | 0.467 / no | 50.977 / 119.443 | 0.361 | 1.000 | 0.758 | 0.644 / no |
| C harmonic seventh ↔ F major seventh | 2 | 72.094 / 1.000 | 0.692 / no | 72.094 / 203.910 | 1.000 | 0.500 | 0.647 | 0.699 / no |
| F harmonic seventh ↔ C major seventh | 1 | 131.816 / 1.000 | 0.502 / no | 131.816 / 203.910 | 1.000 | 0.500 | 0.557 | 0.629 / no |
| F harmonic seventh ↔ D subharmonic seventh | 0 | 122.682 / 0.295 | 0.205 / no | 122.682 / 182.404 | 0.333 | 1.000 | 0.586 | 0.526 / no |
| F harmonic seventh ↔ F♯↑ 7♯9 | 0 | 108.771 / 0.297 | 0.226 / no | 108.771 / 231.174 | 0.236 | 0.500 | 0.571 | 0.419 / no |
| F harmonic seventh ↔ D♯ harmonic seventh | 1 | 68.826 / 0.538 | 0.458 / no | 68.826 / 155.140 | 0.565 | 1.000 | 0.694 | 0.663 / yes |
| F harmonic seventh ↔ F major seventh | 3 | 29.861 / 1.000 | 0.855 / yes | 29.861 / 119.443 | 1.000 | 0.500 | 0.799 | 0.800 / yes |
| C major seventh ↔ D subharmonic seventh | 1 | 80.838 / 0.419 | 0.404 / no | 80.838 / 203.910 | 0.500 | 0.500 | 0.633 | 0.542 / no |
| C major seventh ↔ F♯↑ 7♯9 | 0 | 156.120 / 0.504 | 0.217 / no | 156.120 / 238.886 | 0.309 | 0.200 | 0.502 | 0.358 / no |
| C major seventh ↔ D♯ harmonic seventh | 0 | 80.838 / 0.479 | 0.323 / no | 80.838 / 119.443 | 0.361 | 0.500 | 0.704 | 0.517 / no |
| C major seventh ↔ F major seventh | 2 | 101.955 / 1.000 | 0.647 / no | 101.955 / 203.910 | 1.000 | 1.000 | 0.601 | 0.750 / yes |
| D subharmonic seventh ↔ F♯↑ 7♯9 | 0 | 122.764 / 0.251 | 0.191 / no | 122.764 / 147.428 | 0.191 | 0.500 | 0.612 | 0.429 / no |
| D subharmonic seventh ↔ D♯ harmonic seventh | 0 | 108.492 / 0.302 | 0.228 / no | 108.492 / 168.213 | 0.210 | 1.000 | 0.618 | 0.511 / no |
| D subharmonic seventh ↔ F major seventh | 0 | 147.457 / 0.295 | 0.167 / no | 147.457 / 203.910 | 0.333 | 0.500 | 0.536 | 0.426 / no |
| F♯↑ 7♯9 ↔ D♯ harmonic seventh | 1 | 135.363 / 0.662 | 0.395 / no | 135.363 / 266.871 | 0.406 | 0.500 | 0.511 | 0.457 / no |
| F♯↑ 7♯9 ↔ F major seventh | 0 | 96.398 / 0.297 | 0.244 / no | 96.398 / 231.174 | 0.236 | 0.200 | 0.589 | 0.383 / no |
| D♯ harmonic seventh ↔ F major seventh | 0 | 98.687 / 0.538 | 0.313 / no | 98.687 / 155.140 | 0.565 | 0.500 | 0.644 | 0.538 / no |

### otonal borrowed=1

Before: `otonal borrowed=1 nodes=33 edges=46`; after: `otonal borrowed=1 nodes=33 edges=58`.

- C = C harmonic seventh: 1/1 5/4 3/2 7/4
- F = F harmonic seventh: 4/3 5/3 1/1 7/6
- G = G subharmonic 7sus2 (borrowed): 3/2 12/7 1/1 4/3
- D = D subharmonic seventh: 9/8 9/7 3/2 9/5
- F♯↑ = F♯↑ 7♯9: 7/5 49/30 7/4 49/40
- D♯ = D♯ harmonic seventh: 7/6 35/24 7/4 49/48
- E = E subharmonic seventh (borrowed): 5/4 10/7 5/3 1/1

| Chords (unordered) | Kept | Old mean / root | Old score / edge | New mean / max | New root | Structure | Smooth | New score / edge |
|---|---:|---|---|---|---:|---:|---:|---|
| C harmonic seventh ↔ F harmonic seventh | 1 | 101.955 / 1.000 | 0.547 / no | 101.955 / 203.910 | 1.000 | 1.000 | 0.601 | 0.725 / yes |
| C harmonic seventh ↔ G subharmonic 7sus2 (borrowed) | 2 | 36.857 / 1.000 | 0.745 / yes | 36.857 / 111.731 | 1.000 | 0.500 | 0.793 | 0.772 / yes |
| C harmonic seventh ↔ D subharmonic seventh | 1 | 75.363 / 0.419 | 0.413 / no | 75.363 / 203.910 | 0.500 | 1.000 | 0.642 | 0.621 / no |
| C harmonic seventh ↔ F♯↑ 7♯9 | 1 | 126.259 / 0.504 | 0.362 / no | 126.259 / 231.174 | 0.309 | 0.500 | 0.546 | 0.450 / no |
| C harmonic seventh ↔ D♯ harmonic seventh | 1 | 50.977 / 0.479 | 0.467 / no | 50.977 / 119.443 | 0.361 | 1.000 | 0.758 | 0.644 / no |
| C harmonic seventh ↔ E subharmonic seventh (borrowed) | 2 | 42.234 / 0.598 | 0.616 / no | 42.234 / 84.467 | 0.683 | 1.000 | 0.810 | 0.775 / yes |
| F harmonic seventh ↔ G subharmonic 7sus2 (borrowed) | 2 | 120.964 / 0.419 | 0.444 / no | 120.964 / 231.174 | 0.500 | 0.500 | 0.554 | 0.527 / no |
| F harmonic seventh ↔ D subharmonic seventh | 0 | 122.682 / 0.295 | 0.205 / no | 122.682 / 182.404 | 0.333 | 1.000 | 0.586 | 0.526 / no |
| F harmonic seventh ↔ F♯↑ 7♯9 | 0 | 108.771 / 0.297 | 0.226 / no | 108.771 / 231.174 | 0.236 | 0.500 | 0.571 | 0.419 / no |
| F harmonic seventh ↔ D♯ harmonic seventh | 1 | 68.826 / 0.538 | 0.458 / no | 68.826 / 155.140 | 0.565 | 1.000 | 0.694 | 0.663 / yes |
| F harmonic seventh ↔ E subharmonic seventh (borrowed) | 2 | 59.721 / 0.374 | 0.523 / no | 59.721 / 119.443 | 0.406 | 1.000 | 0.742 | 0.672 / no |
| G subharmonic 7sus2 (borrowed) ↔ D subharmonic seventh | 1 | 87.835 / 1.000 | 0.568 / no | 87.835 / 203.910 | 1.000 | 0.500 | 0.622 | 0.661 / yes |
| G subharmonic 7sus2 (borrowed) ↔ F♯↑ 7♯9 | 0 | 145.267 / 0.335 | 0.183 / no | 145.267 / 231.174 | 0.236 | 0.200 | 0.521 | 0.349 / no |
| G subharmonic 7sus2 (borrowed) ↔ D♯ harmonic seventh | 0 | 87.835 / 0.432 | 0.298 / no | 87.835 / 231.174 | 0.265 | 0.500 | 0.601 | 0.442 / no |
| G subharmonic 7sus2 (borrowed) ↔ E subharmonic seventh (borrowed) | 1 | 61.242 / 0.662 | 0.507 / no | 61.242 / 111.731 | 0.406 | 0.500 | 0.746 | 0.575 / no |
| D subharmonic seventh ↔ F♯↑ 7♯9 | 0 | 122.764 / 0.251 | 0.191 / no | 122.764 / 147.428 | 0.191 | 0.500 | 0.612 | 0.429 / no |
| D subharmonic seventh ↔ D♯ harmonic seventh | 0 | 108.492 / 0.302 | 0.228 / no | 108.492 / 168.213 | 0.210 | 1.000 | 0.618 | 0.511 / no |
| D subharmonic seventh ↔ E subharmonic seventh (borrowed) | 0 | 117.596 / 0.471 | 0.265 / no | 117.596 / 203.910 | 0.289 | 1.000 | 0.578 | 0.511 / no |
| F♯↑ 7♯9 ↔ D♯ harmonic seventh | 1 | 135.363 / 0.662 | 0.395 / no | 135.363 / 266.871 | 0.406 | 0.500 | 0.511 | 0.457 / no |
| F♯↑ 7♯9 ↔ E subharmonic seventh (borrowed) | 0 | 84.025 / 0.306 | 0.266 / no | 84.025 / 231.174 | 0.213 | 0.500 | 0.607 | 0.432 / no |
| D♯ harmonic seventh ↔ E subharmonic seventh (borrowed) | 0 | 68.826 / 0.335 | 0.297 / no | 68.826 / 119.443 | 0.236 | 1.000 | 0.725 | 0.572 / no |

### utonal borrowed=0

Before: `utonal borrowed=0 nodes=24 edges=32`; after: `utonal borrowed=0 nodes=24 edges=42`.

- C = C subharmonic seventh: 1/1 8/7 4/3 8/5
- G = G subharmonic seventh: 3/2 12/7 1/1 6/5
- F = D♭↓ major seventh: 16/15 4/3 8/5 1/1
- B♭↓ = B♭↓ harmonic seventh: 16/9 10/9 4/3 14/9
- G♭↓ = G♭↓ subharmonic 7♯9: 10/7 80/49 8/7 60/49
- A♭ = A♭ major seventh: 8/5 1/1 6/5 3/2

| Chords (unordered) | Kept | Old mean / root | Old score / edge | New mean / max | New root | Structure | Smooth | New score / edge |
|---|---:|---|---|---|---:|---:|---:|---|
| C subharmonic seventh ↔ G subharmonic seventh | 1 | 101.955 / 1.000 | 0.547 / no | 101.955 / 203.910 | 1.000 | 1.000 | 0.601 | 0.725 / yes |
| C subharmonic seventh ↔ D♭↓ major seventh | 3 | 29.861 / 0.374 | 0.667 / no | 29.861 / 119.443 | 0.406 | 0.500 | 0.799 | 0.651 / no |
| C subharmonic seventh ↔ B♭↓ harmonic seventh | 1 | 75.363 / 0.419 | 0.413 / no | 75.363 / 203.910 | 0.500 | 1.000 | 0.642 | 0.621 / no |
| C subharmonic seventh ↔ G♭↓ subharmonic 7♯9 | 1 | 126.259 / 0.504 | 0.362 / no | 126.259 / 231.174 | 0.309 | 0.500 | 0.546 | 0.450 / no |
| C subharmonic seventh ↔ A♭ major seventh | 2 | 72.094 / 0.598 | 0.571 / no | 72.094 / 203.910 | 0.683 | 0.500 | 0.647 | 0.619 / no |
| G subharmonic seventh ↔ D♭↓ major seventh | 1 | 131.816 / 0.246 | 0.276 / no | 131.816 / 203.910 | 0.289 | 0.500 | 0.557 | 0.451 / no |
| G subharmonic seventh ↔ B♭↓ harmonic seventh | 0 | 122.682 / 0.295 | 0.205 / no | 122.682 / 182.404 | 0.333 | 1.000 | 0.586 | 0.526 / no |
| G subharmonic seventh ↔ G♭↓ subharmonic 7♯9 | 0 | 108.771 / 0.297 | 0.226 / no | 108.771 / 231.174 | 0.236 | 0.500 | 0.571 | 0.419 / no |
| G subharmonic seventh ↔ A♭ major seventh | 3 | 29.861 / 0.374 | 0.667 / no | 29.861 / 119.443 | 0.406 | 0.500 | 0.799 | 0.651 / no |
| D♭↓ major seventh ↔ B♭↓ harmonic seventh | 1 | 80.838 / 0.662 | 0.477 / no | 80.838 / 203.910 | 0.406 | 0.500 | 0.633 | 0.518 / no |
| D♭↓ major seventh ↔ G♭↓ subharmonic 7♯9 | 0 | 156.120 / 0.215 | 0.130 / no | 156.120 / 238.886 | 0.175 | 0.200 | 0.502 | 0.325 / no |
| D♭↓ major seventh ↔ A♭ major seventh | 2 | 101.955 / 1.000 | 0.647 / no | 101.955 / 203.910 | 1.000 | 1.000 | 0.601 | 0.750 / yes |
| B♭↓ harmonic seventh ↔ G♭↓ subharmonic 7♯9 | 0 | 122.764 / 0.251 | 0.191 / no | 122.764 / 147.428 | 0.191 | 0.500 | 0.612 | 0.429 / no |
| B♭↓ harmonic seventh ↔ A♭ major seventh | 0 | 147.457 / 0.471 | 0.220 / no | 147.457 / 203.910 | 0.289 | 0.500 | 0.536 | 0.415 / no |
| G♭↓ subharmonic 7♯9 ↔ A♭ major seventh | 0 | 96.398 / 0.306 | 0.247 / no | 96.398 / 231.174 | 0.213 | 0.200 | 0.589 | 0.377 / no |

### utonal borrowed=1

Before: `utonal borrowed=1 nodes=33 edges=46`; after: `utonal borrowed=1 nodes=33 edges=58`.

- C = C subharmonic seventh: 1/1 8/7 4/3 8/5
- G = G subharmonic seventh: 3/2 12/7 1/1 6/5
- F = F 7sus2 (borrowed): 4/3 3/2 1/1 7/6
- B♭↓ = B♭↓ harmonic seventh: 16/9 10/9 4/3 14/9
- G♭↓ = G♭↓ subharmonic 7♯9: 10/7 80/49 8/7 60/49
- A♭ = A♭ harmonic seventh (borrowed): 8/5 1/1 6/5 7/5

| Chords (unordered) | Kept | Old mean / root | Old score / edge | New mean / max | New root | Structure | Smooth | New score / edge |
|---|---:|---|---|---|---:|---:|---:|---|
| C subharmonic seventh ↔ G subharmonic seventh | 1 | 101.955 / 1.000 | 0.547 / no | 101.955 / 203.910 | 1.000 | 1.000 | 0.601 | 0.725 / yes |
| C subharmonic seventh ↔ F 7sus2 (borrowed) | 2 | 36.857 / 1.000 | 0.745 / yes | 36.857 / 111.731 | 1.000 | 0.500 | 0.793 | 0.772 / yes |
| C subharmonic seventh ↔ B♭↓ harmonic seventh | 1 | 75.363 / 0.419 | 0.413 / no | 75.363 / 203.910 | 0.500 | 1.000 | 0.642 | 0.621 / no |
| C subharmonic seventh ↔ G♭↓ subharmonic 7♯9 | 1 | 126.259 / 0.504 | 0.362 / no | 126.259 / 231.174 | 0.309 | 0.500 | 0.546 | 0.450 / no |
| C subharmonic seventh ↔ A♭ harmonic seventh (borrowed) | 2 | 42.234 / 0.598 | 0.616 / no | 42.234 / 84.467 | 0.683 | 1.000 | 0.810 | 0.775 / yes |
| G subharmonic seventh ↔ F 7sus2 (borrowed) | 2 | 120.964 / 0.419 | 0.444 / no | 120.964 / 231.174 | 0.500 | 0.500 | 0.554 | 0.527 / no |
| G subharmonic seventh ↔ B♭↓ harmonic seventh | 0 | 122.682 / 0.295 | 0.205 / no | 122.682 / 182.404 | 0.333 | 1.000 | 0.586 | 0.526 / no |
| G subharmonic seventh ↔ G♭↓ subharmonic 7♯9 | 0 | 108.771 / 0.297 | 0.226 / no | 108.771 / 231.174 | 0.236 | 0.500 | 0.571 | 0.419 / no |
| G subharmonic seventh ↔ A♭ harmonic seventh (borrowed) | 2 | 59.721 / 0.374 | 0.523 / no | 59.721 / 119.443 | 0.406 | 1.000 | 0.742 | 0.672 / no |
| F 7sus2 (borrowed) ↔ B♭↓ harmonic seventh | 1 | 87.835 / 1.000 | 0.568 / no | 87.835 / 203.910 | 1.000 | 0.500 | 0.622 | 0.661 / yes |
| F 7sus2 (borrowed) ↔ G♭↓ subharmonic 7♯9 | 0 | 145.267 / 0.335 | 0.183 / no | 145.267 / 231.174 | 0.236 | 0.200 | 0.521 | 0.349 / no |
| F 7sus2 (borrowed) ↔ A♭ harmonic seventh (borrowed) | 1 | 61.242 / 0.662 | 0.507 / no | 61.242 / 111.731 | 0.406 | 0.500 | 0.746 | 0.575 / no |
| B♭↓ harmonic seventh ↔ G♭↓ subharmonic 7♯9 | 0 | 122.764 / 0.251 | 0.191 / no | 122.764 / 147.428 | 0.191 | 0.500 | 0.612 | 0.429 / no |
| B♭↓ harmonic seventh ↔ A♭ harmonic seventh (borrowed) | 0 | 117.596 / 0.471 | 0.265 / no | 117.596 / 203.910 | 0.289 | 1.000 | 0.578 | 0.511 / no |
| G♭↓ subharmonic 7♯9 ↔ A♭ harmonic seventh (borrowed) | 0 | 84.025 / 0.306 | 0.266 / no | 84.025 / 231.174 | 0.213 | 0.500 | 0.607 | 0.432 / no |

Exact reciprocal pairs (for example C/F harmonic seventh versus C/G subharmonic seventh, and C/D versus C/B♭↓) match in all new affinity components; the tests additionally mirror individual chords directly rather than assuming preferred degree rankings mirror. Conventional major-seventh root naming is intentionally not an automatic reciprocal interpretation.
