#ifndef _PLAINSONG_H_
#define _PLAINSONG_H_

#include "../src/instruments/GenericInstrument.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/PercussionTrack.h"
#include "../src/model/Song.h"

#include <memory>

// A grand piano on track 0 and percussion on track 1, spread across the stage.
inline void fillPlainSong(Song & song, const InstrumentProvider & provider) {
  auto piano = std::make_unique<GenericInstrument>();
  piano->setFrom("piano.acoustic.grand");
  piano->prepare(provider);
  song.addInstrument(std::move(piano));
  auto piano_track = std::make_unique<InstrumentTrack>(0);
  piano_track->setAzimuth(-30);
  piano_track->setDistance(2);
  song.addTrack(std::move(piano_track));
  auto drum_track = std::make_unique<PercussionTrack>();
  drum_track->setAzimuth(30);
  drum_track->setDistance(3);
  song.addTrack(std::move(drum_track));
}

#endif
