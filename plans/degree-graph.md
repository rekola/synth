# Degree graph: structure and affinity

What the graph is built on, what was looked at, and what is open. The affinity is symmetric and provisional, not a theory of
resolution. The nodes are the degrees of the song's scale (`docs/user-interface.md`, Degree graph).

## The principle

The graph is of the harmonic structure of the gamut, whatever the chords on its degrees: if the preferred chords changed, the paths and
the places would stay. Holding Shift chooses among destinations and changes neither.

## What it uses

`degreeAffinity()`: take the exact interval between two degrees, remove the powers of two, `height = log2(odd(n)*odd(d))`, and
`affinity = min(1, log2(3)/height)`. A fifth or a fourth is 1, 5/4 or 8/5 0.68, 7/4 or 8/7 0.56, two fifths 0.5. It has no weights and is the same for
the reciprocal interval.

`degreeEdges()` joins every pair whose `odd(n)*odd(d)` is at most 9 (3/2, 5/4, 7/4, 9/8 and their inversions), each degree to its two nearest, and the nearest pairs that join parts left apart. Without
the first rule a 9/8 was joined or not according to how many nearer degrees its two ends happened to have. Pairs equally near are
taken or left together, because so many are equal that any choice among them would be one of order. Otonal and utonal have 28 edges on 17 degrees,
the Diamond 19 on 13, and utonal's are the mirror of otonal's.

## The four relationships looked at

- **Simplicity of the exact interval** is the affinity.
- **Reciprocals.** The affinity cannot tell an interval from its reciprocal, so the two scales have mirrored graphs. A note and its *own* reciprocal are something
  else: their interval is a square (3/2 and 4/3 are 9/8 apart, 0.5; 7/4 and 8/7 are 49/32, 0.28; 7/5 and 10/7 are 50/49, 0.15). An edge
  for it would join notes that are far apart in harmony, and otonal has only one such pair, F and G. It is a symmetry of the
  whole and not a nearness of two notes.
- **Identities of the Diamond.** Two of its notes p/q are related if they share the p or the q (they are then in one otonal or utonal chord of the diamond). 36 of
  its 78 pairs are, and so are 18 of the Diamond's 19 edges, all but F–G (9/8), though the affinity knows nothing of identities. The relation alone is yes or no and would
  give 36 equal edges. With the eleven identities of the Extended Diamond every degree is such a ratio, and 96 of otonal's
  136 pairs are related, which is too many to tell anything.
- **The harmonic and arithmetic means.** The notes of the core are means of the octave, the fourth and the fifth. The relation is of three notes and depends
  on the octave each is taken in. In otonal 33 triples of a mean and its two ends are found, many of which nobody would hear as such (affinities down to 0.24 between the mean and an
  end). Restricted to the construction itself it has only the core.

The last two are structural facts that a combined score would have to weigh against each other with no ground for the weights, so nothing is
combined.

## The chords

The comparison of two Tenors or two Altos (`movement()`) is information beside a transition and makes no edge and no place. Its score is
0.10 exact notes in common, 0.50 voice leading (`exp(-0.5*(mean/200 + largest/400))` over the best pairing of the voices),
0.25 degree affinity and 0.15 likeness of structure. The weights are a first guess and have not been tested on listeners.

Between G and F it gives 0.51 for the Tenors and 0.50 for the Altos: an Alto of more notes on one side does not make two degrees look far apart. The two are a 9/8 apart
(0.5), which is an edge.

## Open

1. **The ideal structural model.** Whether the means or the identities should show in the graph as something else than a score: as kinds of edges, say, or as places.
2. **Two nearest** as the least number of edges per degree, and 9 as the product that always makes one, are chosen for legibility.
3. **Direction.** Which degree wants to go to which would need evidence that geometry does not give.
4. **Modulation.** No edge leaves the scale. How the graph should meet a change of scale is not decided.
5. Whether the comparison of the chords is worth showing.
