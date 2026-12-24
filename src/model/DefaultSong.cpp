#include "DefaultSong.h"

#include "../instruments/GenericInstrument.h"
#include "Group.h"
#include "InstrumentTrack.h"
#include "PercussionTrack.h"
#include "Song.h"

#include <memory>

void fillDefaultSong(Song & song, const InstrumentProvider & provider) {
  song.setScale(Scale::OTONAL);
  song.setTempo(120);

  auto drums = std::make_unique<PercussionTrack>();
  drums->setDistance(1);
  song.addTrack(std::move(drums));

  // Bass, tenor and upper part, the upper two spread to the sides.
  struct Part {
    const char * instrument;
    float azimuth;
  };
  auto group = std::make_unique<Group>();
  group->setName("Stack");
  int index = 0;
  for (auto [name, azimuth] : {Part{"bass.electric.finger", 0}, Part{"string.bowed.cello", -30}, Part{"piano.electric.tine", 30}}) {
    auto instrument = std::make_unique<GenericInstrument>();
    instrument->setFrom(name);
    instrument->prepare(provider);
    song.addInstrument(std::move(instrument));
    auto track = std::make_unique<InstrumentTrack>(index++);
    track->setAzimuth(azimuth);
    track->setDistance(1);
    group->addChild(std::move(track));
  }
  song.addTrack(std::move(group));
}
