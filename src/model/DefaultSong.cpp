#include "DefaultSong.h"

#include "../instruments/GenericInstrument.h"
#include "Group.h"
#include "InstrumentTrack.h"
#include "PercussionTrack.h"
#include "SendLevels.h"
#include "Song.h"

#include <memory>

void fillDefaultSong(Song & song, const InstrumentProvider & provider) {
  song.setScale(Scale::OTONAL);
  song.setTempo(120);

  auto drums = std::make_unique<PercussionTrack>();
  drums->setDistance(1);
  song.addTrack(std::move(drums));

  // The bass plays the Bass register, the piano the ones above it.
  struct Part {
    const char * instrument;
    float azimuth;
    float volume_db;
  };
  auto group = std::make_unique<Group>();
  group->setName("Stack");
  int index = 0;
  // The piano is turned down so that its full chords stay under the master limiter.
  for (auto [name, azimuth, volume_db] : {Part{"bass.electric.finger", 0, 0}, Part{"piano.electric.fm", 30, -6}}) {
    auto instrument = std::make_unique<GenericInstrument>();
    instrument->setFrom(name);
    instrument->prepare(provider);
    song.addInstrument(std::move(instrument));
    auto track = std::make_unique<InstrumentTrack>(index++);
    track->setAzimuth(azimuth);
    track->setDistance(1);
    track->setSendMain(sendDbToLinear(volume_db));
    group->addChild(std::move(track));
  }
  song.addTrack(std::move(group));
}
