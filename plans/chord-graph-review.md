# Chord graph: affinity model

What the edges of the chord graph measure, and what is open. The affinity is exploratory and symmetric, not a directional theory of resolution.
The nodes are the chords of the current catalogue (`docs/extended-diamond.md`, Chords).

## The metric

Each component ranges from zero to one:

- **Exact retention**: intersection of rational pitch classes divided by the greater chord cardinality (0.10). A shared tempered key is not enough.
- **Voice leading** (0.50): global minimum total circular distance, allowing extra voices to merge/split and including their nearest distance in the optimization. Among equal totals minimize the largest movement. Smoothness is `exp(-0.5*(mean/200 + largest/400))`. Maximum movement complements mean; larger/unequal sets are compared explicitly.
- **Root/top lattice** (0.25): remove powers of two from the reduced exact root interval, then `height=log2(odd(n)*odd(d))`; affinity is `min(1,log2(3)/height)` (unison is 1). A fifth or fourth scores 1, two fifths 0.5. This measures a local interval, not complexity of either pitch relative to the tonic. Reciprocal intervals agree.
- **Structure** (0.15): Jaccard overlap of exact intervals from the root/top oriented along the chord's own harmonic direction, excluding unison. Mirrored harmonic/subharmonic structures agree. Not a claim that identical chords must form the best progression.

These are provisional, interpretable defaults. Voice movement is half the score; retention is only a complementary bonus. Root and structure together contribute 0.40, useful for parallel chords without common tones. A 0.10 change in any component changes the score by its weight times 0.10. Lowering mean/maximum characteristic distances favors narrow movement and makes all moderate moves less strong; raising them gives structure/root more influence. The relative score is not calibrated to listeners and does not encode destination stability, tension, tonic-relative function, or asymmetry. Those need musical evidence independent of geometry. No 12-EDO approximation table or degree-specific exception.

The model keeps the absolute score as the layout edge weight, joins each preferred chord to its two best and adds a connecting tree, so alternatives do not
monopolize the network. Exact root or top and the correct voice pairing are used for audition.

## Open

- The weights have not been tested on listeners, and the graph's readability has not been judged interactively with the current chords.
- A key without Shift plays a Tenor while the node it goes to is the Alto; six notes of a scale have a Tenor only and so no node.
- An asymmetric part (which chord wants to resolve to which) would need evidence that geometry does not give.
