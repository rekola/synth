#ifndef _SAMPLEVARIANTS_H_
#define _SAMPLEVARIANTS_H_

#include "SampleContent.h"

#include <cstddef>

// Builds the tempo- and pitch-adjusted audio of a sample clip on a thread of its own, so a launch on a live
// engine never runs the whole-buffer SoundTouch pass in a callback or on a render worker. The result lands in
// the cache every copy of the content shares (SampleContent::getStretchedBuffer()); an edit to the content gives
// it a cache of its own, so a result built from the old audio is never found by the new.
namespace sample_variants {

enum class Request {
  QUEUED,  // asked for now, or was already
  BUSY,    // the queue was being used by the builder: ask again next block
};

// Never waits. A variant already asked for (same cache, tempo and shift) is not asked for again.
Request request(const SampleContent & content, int output_rate, int song_tempo, double shift_cents);

// Variants asked for and not yet stored.
size_t pending();
// Waits until there are none (tests).
void drain();

} // namespace sample_variants

#endif
