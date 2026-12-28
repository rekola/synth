#ifndef _INSTRUMENTTRACKSTATE_H_
#define _INSTRUMENTTRACKSTATE_H_

#include "../model/NoteCoordinate.h"
#include "../model/SharedOvertones.h"
#include "../model/Tuning.h"
#include "../model/InstrumentPool.h" // getInstrumentSource() below indexes into it directly - needs
                    // the complete type, not just TrackState.h's own forward declaration.

#include "../model/CompiledTracks.h"
#include "../model/InstrumentTrack.h"
#include "LeafTrackState.h"
#include "ModulationCurve.h"
#include "RenderContext.h"
#include "../util/Velocity.h"

#include <algorithm>
#include <cmath>

                    // The LeafTrackState (see its own doc comment) for a pool-resolved, pitched
                    // instrument: on top of the plain voices_/mute/solo/sends/azimuth
                    // bookkeeping every leaf track shares, this adds instrument_id_ resolution
                    // and everything that follows from notes actually having pitch/identity -
                    // note columns doubling as a chord, per-note aftertouch/channel pressure,
                    // identity-based retrigger cutoff, SF2 exclusive-class choking. SampleTrackState
                    // (raw one-shot sample playback, no pitch/identity/chord concept at all)
                    // is LeafTrackState's other direct subclass, not this one.
                    class InstrumentTrackState : public LeafTrackState {
                     public:
                      explicit InstrumentTrackState(const ChannelConfiguration & channel_config, bool solo, bool muted, int track_id, int instrument_id, const SphericalPosition & position, const SendLevels & sends)
                          : LeafTrackState(channel_config, solo, muted, track_id, position, sends), instrument_id_(instrument_id),
                            curves_{ModulationCurve(channel_config.getAudioOutSampleRate()), ModulationCurve(channel_config.getAudioOutSampleRate()), ModulationCurve(channel_config.getAudioOutSampleRate()), ModulationCurve(channel_config.getAudioOutSampleRate()), ModulationCurve(channel_config.getAudioOutSampleRate())} {}

                      // Which Track this state's notes should play through - resolved once per
                      // render()/live note-on call (Player.cpp's PLAY_NOTE/NOTE_PRESSURE
                      // handling calls this directly too, on whatever InstrumentPool it has in
                      // scope), not once per individual note - every note in one call
                      // currently shares one instrument. Default: this track's own
                      // instrument_id_ pool index. PercussionTrackState (PercussionTrack.cpp,
                      // local to it) overrides this to ignore instrument_id_ entirely and
                      // return `instruments`'s own getDefaultKitInstrument() instead - see its
                      // own class comment for why it has no pool index of its own to resolve.
                      virtual const Track * getInstrumentSource(const InstrumentPool & instruments) const {
                        return instruments.getByIndex(instrument_id_);
                      }

                      int getInstrumentId() const { return instrument_id_; }

                      void setSpatialMode(SpatialMode mode) { spatial_mode_ = mode; }

                      AudioBuffer render(int frames, const InstrumentPool & instruments, RenderContext & context) override {
                        clearFinishedVoices();

                        // A stop or seek ends the slides: voices keep the pitch they have, and
                        // no later note inherits a half-done glide.
                        if (context.getTransportEpoch() != slide_epoch_) {
                          slide_epoch_ = context.getTransportEpoch();
                          for (auto & [column, rate] : glide_rates_) rate.frames_left = 0; // voices hold the pitch they have
                          for (auto & [column, rate] : overtone_rates_) rate.frames_left = 0; // and the profile
                          vibrato_.stop();
                          tremolo_.stop();
                          if (!pitch_slides_.empty()) {
                            completed_slide_cents_ = slidePosition(0);
                            pitch_slides_.clear();
                            slide_ramp_pending_ = true; // one more call flattens the voices' ramp
                          }
                        }

                        // Render each chunk (processing note-on/off events as they come due)
                        // without committing to a final shape up front - a voice triggered
                        // mid-block can carry a send no earlier chunk this block had. Collect
                        // the chunks and decide the accumulator's real shape only once every
                        // chunk is known, from what actually came back.
                        std::vector<std::pair<int, AudioBuffer> > chunks;

                        followRoutings(context);
                        auto instrument = getInstrumentSource(instruments);
                        if (instrument) {
                          // Leaf renders on this thread are sequential; all voice curves
                          // must survive until its voices finish the block.
                          static thread_local std::array<ModulationScratch, kVoiceCurves> scratch;
                          std::array<const float *, kVoiceCurves> modulation;
                          for (size_t c = 0; c < curves_.size(); c++) modulation[c] = curves_[c].render(frames, context, getTrackId(), scratch[c]);
                          const bool own_pitch = voice_curves_.perVoice(kPitchCurve);
                          auto & pending_events = context.getPendingEvents(getTrackId());
                          auto & pending_azimuth = context.getPendingAzimuthTicks(getTrackId());
                          auto & pending_slides = context.getPendingPitchSlides(getTrackId());
                          auto & pending_glides = context.getPendingPitchGlides(getTrackId());
                          auto & pending_wobbles = context.getPendingWobbles(getTrackId());
                          auto & pending_overtones = context.getPendingOvertoneGlides(getTrackId());

                          for (int i = 0; i < frames;) {
                            int render_size = frames - i;
                            // The song's pitch here: a note started in this chunk starts at it.
                            global_cents_ = context.globalPitchCents(i);
                            // Level/position commands first, so a note starting on this frame sees them.
                            render_size = applyDueControls(context, i, render_size);
                            // Note events and azimuth-slide ticks are two independent timelines
                            // (see RenderContext.h) that can land on different frames within
                            // the same block, so each only asserts that `i` never overshoots
                            // its own next entry - not that every stop lands exactly on this
                            // source's entry, which the other source's own boundary can now
                            // force too.
                            if (!pending_events.empty()) {
                              auto it = pending_events.begin();
                              assert(i <= it->first);
                              if (i == it->first) {
                                for (auto & ev : it->second) {
                                  if (ev.isStopAll()) {
                                    stopAllVoices();
                                  } else if (ev.isAftertouch()) {
                                    notePressure(ev.getId(), ev.getVelocity());
                                  } else if (ev.isOff()) {
                                    noteOff(ev.getId(), velocity::fromFloat(ev.getVelocity()));
                                  } else {
                                    // ev.getNoteCoordinate(): the note's own stable coordinate,
                                    // built once at SongState.h's scheduling loop from its
                                    // authored (track, row, column) position - what
                                    // InstrumentVoice's own constructor derives this note's start
                                    // phase from, decorrelating repeated/unison identical
                                    // oscillators so they don't comb-filter when summed. The
                                    // live-audition path (Player.cpp) calls the same noteOn().
                                    note_override_ = ev.getNoteOverride();
                                    // A 0Gxx row glides the column's sounding note instead of
                                    // starting this one, a 0Hxx row its overtone profile; with
                                    // nothing sounding it plays as usual.
                                    if (note_override_.has_overtone_glide) {
                                      if (!startOvertoneGlide(ev.getId(), ev.getTuning(), ev.getNoteValue(), context.getScaleCorrections()))
                                        noteOn(ev.getId(), *instrument, ev.getTuning(), ev.getVelocity(), ev.getNoteValue(), ev.getNoteCoordinate());
                                    } else if (!(note_override_.has_glide && startGlide(ev.getId(), ev.getTuning(), ev.getNoteValue()))) {
                                      noteOn(ev.getId(), *instrument, ev.getTuning(), ev.getVelocity(), ev.getNoteValue(), ev.getNoteCoordinate());
                                    }
                                    note_override_ = {};
                                  }
                                }
                                it = pending_events.erase(it);
                              }
                              if (it != pending_events.end() && it->first - i < render_size) render_size = it->first - i;
                            }

                            if (!pending_azimuth.empty()) {
                              auto it = pending_azimuth.begin();
                              assert(i <= it->first);
                              if (i == it->first) {
                                adjustAzimuth(it->second);
                                it = pending_azimuth.erase(it);
                              }
                              if (it != pending_azimuth.end() && it->first - i < render_size) render_size = it->first - i;
                            }

                            if (!pending_slides.empty()) {
                              auto it = pending_slides.begin();
                              assert(i <= it->first);
                              if (i == it->first) {
                                for (auto & slide : it->second) {
                                  if (slide.frames > 0 && slide.cents != 0.0f) pitch_slides_.push_back({static_cast<double>(slide.cents), slide.frames, 0});
                                }
                                it = pending_slides.erase(it);
                              }
                              if (it != pending_slides.end() && it->first - i < render_size) render_size = it->first - i;
                            }

                            if (!pending_glides.empty()) {
                              auto it = pending_glides.begin();
                              assert(i <= it->first);
                              if (i == it->first) {
                                for (auto & glide : it->second) {
                                  // Column -1 is every column with a voice; a later entry for one
                                  // column overrides it.
                                  if (glide.column >= 0) {
                                    setGlideRate(glide.column, glide);
                                  } else {
                                    for (auto & [column, voices] : voices_) setGlideRate(column, glide);
                                  }
                                }
                                it = pending_glides.erase(it);
                              }
                              if (it != pending_glides.end() && it->first - i < render_size) render_size = it->first - i;
                            }
                            if (!pending_overtones.empty()) {
                              auto it = pending_overtones.begin();
                              assert(i <= it->first);
                              if (i == it->first) {
                                for (auto & glide : it->second) {
                                  if (glide.column >= 0) {
                                    setOvertoneRate(glide.column, glide);
                                  } else {
                                    for (auto & [column, voices] : voices_) setOvertoneRate(column, glide);
                                  }
                                }
                                it = pending_overtones.erase(it);
                              }
                              if (it != pending_overtones.end() && it->first - i < render_size) render_size = it->first - i;
                            }
                            if (!pending_wobbles.empty()) {
                              auto it = pending_wobbles.begin();
                              assert(i <= it->first);
                              if (i == it->first) {
                                for (auto & wobble : it->second) (wobble.tremolo ? tremolo_ : vibrato_).start(wobble);
                                it = pending_wobbles.erase(it);
                              }
                              if (it != pending_wobbles.end() && it->first - i < render_size) render_size = it->first - i;
                            }
                            for (auto * rates : {&glide_rates_, &overtone_rates_})
                              for (auto & [column, rate] : *rates)
                                if (rate.frames_left > 0) render_size = std::min(render_size, rate.frames_left);

                            // A running slide ends exactly where its row does, so cut the chunk
                            // there: the voices interpolate over a whole chunk.
                            for (auto & slide : pitch_slides_) render_size = std::min(render_size, slide.length - slide.elapsed);
                            render_size = context.nextGlobalPitchBreak(i, i + render_size) - i;
                            // A routed pitch bends by straight lines over a chunk, so keep them short.
                            const float * pitch = modulation[kPitchCurve];
                            const float * volume = modulation[kVolumeCurve];
                            for (auto * wobble : {&vibrato_, &tremolo_})
                              if (wobble->framesLeft() > 0) render_size = std::min(render_size, wobble->framesLeft());
                            for (auto & [column, voices] : voices_)
                              for (auto & voice : voices)
                                if (voice->isWaiting()) render_size = std::min(render_size, voice->framesToStart());
                            const bool bent = pitch || vibrato_.active() || own_pitch, shaken = tremolo_.active();
                            if (bent || shaken) render_size = std::min(render_size, kPitchChunk);

                            advancePitchSlides(render_size, global_cents_, context.globalPitchCents(i + render_size));
                            advancePitchGlides(render_size);
                            advanceOvertoneGlides(render_size);
                            // Told also when it has just ended, so no voice keeps an old curve.
                            for (size_t c = 0; c < curves_.size(); c++) {
                              // What differs from note to note is set per voice, as it is rendered.
                              if (c == kPitchCurve || c == kVolumeCurve || voice_curves_.perVoice(c) || (!modulation[c] && !modulating_[c])) continue;
                              for (auto & [column, voices] : voices_)
                                for (auto & voice : voices) voice->setModulation(voiceCurveTarget(static_cast<int>(c)), modulation[c] ? modulation[c] + i : nullptr);
                            }
                            if (bent || pitch_offset_set_) {
                              double start = pitch ? pitch[i] : 0.0, end = pitch ? pitch[std::min(i + render_size, frames - 1)] : 0.0;
                              if (vibrato_.active()) {
                                const int sample_rate = getChannelConfiguration().getAudioOutSampleRate();
                                start += vibrato_.value();
                                for (int k = 0; k < render_size; k++) vibrato_.next(sample_rate);
                                end += vibrato_.value();
                              }
                              pitch_offset_set_ = bent;
                              chunk_pitch_start_ = start;
                              chunk_pitch_end_ = end;
                              for (auto & [column, voices] : voices_)
                                for (auto & voice : voices) voice->setPitchOffset(start, end);
                            }
                            for (size_t c = 0; c < curves_.size(); c++) chunk_curves_[c] = modulation[c] ? modulation[c] + i : nullptr;
                            const RowStart * row = context.getRows().at(i);
                            const int tempo_samples = std::max(1, context.getChannelConfiguration().getSampleInterval(static_cast<int>(context.getBpm(0))));
                            chunk_row_samples_ = row ? std::max(1, row->row_samples) : tempo_samples;
                            chunk_tempo_samples_ = tempo_samples;
                            chunks.emplace_back(i, renderVoices(render_size));
                            if (shaken) {
                              const int sample_rate = getChannelConfiguration().getAudioOutSampleRate();
                              std::array<float, kPitchChunk> level;
                              for (int k = 0; k < render_size; k++) level[static_cast<size_t>(k)] = tremolo_.next(sample_rate) + (volume ? volume[i + k] : 0.0f);
                              scaleByDecibels(chunks.back().second, level.data(), render_size);
                            } else if (volume) {
                              scaleByDecibels(chunks.back().second, volume + i, render_size);
                            }
                            i += render_size;
                          }
                          for (size_t c = 0; c < curves_.size(); c++) modulating_[c] = modulation[c] != nullptr || voice_curves_.perVoice(c);
                        } else {
                          applyAllControls(context, frames);
                        }

                        bool has_main = false;
                        AudioFlags metadata;
                        for (auto & [pos, s] : chunks) {
                          has_main = has_main || s.hasChannel(Channel::Main);
                          metadata |= s.metadata();
                        }
                        metadata.set(AudioFlag::Solo, isSolo());
                        AudioBuffer data(has_main ? getChannelConfiguration().numberOfChannels() : 0, metadata, frames);
                        data.setBpm(context.getBpm(frames - 1));
                        data.zero();
                        for (auto & [pos, s] : chunks) data.assignNamed(s, pos);
                        applyPerformanceAudio(data);

                        // getSends()/getPosition().azimuth are already this block's own
                        // post-glide values - every chunk's own renderVoices() call above
                        // already advanced them via advanceSendRamps()/advanceAzimuthRamp() -
                        // so this overwrite of that call's own TrackInfo (real RMS/clipping
                        // now known for the whole block, not just one chunk) still carries
                        // the live values forward correctly.
                        setTrackInfo(TrackInfo(isActive(), data.isClipping(), data.calculateMainRMS(), getSends().main, getSends().a, getSends().b, getPosition().azimuth, true).withFlags(data.flags()));

                        // Where a note auditioned before the next block starts.
                        global_cents_ = context.globalPitchCents(frames);
                        return data;
                      }

                      static constexpr size_t kPitchCurve = static_cast<size_t>(voiceCurveOf(ModulationTarget::PITCH));
                      static constexpr size_t kVolumeCurve = static_cast<size_t>(voiceCurveOf(ModulationTarget::VOLUME));
                      static constexpr int kPitchChunk = 128;

                      static void scaleByDecibels(AudioBuffer & buffer, const float * decibels, int frames) {
                        const int channels = buffer.numberOfChannels();
                        constexpr float kOctavesPerDecibel = 0.16609640474f; // log2(10) / 20
                        for (int k = 0; k < frames; k++) {
                          const float gain = std::exp2(decibels[k] * kOctavesPerDecibel);
                          for (int c = 0; c < channels; c++) buffer.getChannelData(c)[k] *= gain;
                        }
                      }

                      // Time the pressure takes to cover most of a step.
                      static constexpr float kPressureSeconds = 0.01f;

                      // What prepareVoice() computes, for the one voice this thread is rendering.
                      static ModulationScratch & pressedScratch(size_t curve) {
                        static thread_local std::array<ModulationScratch, kVoiceCurves> scratch;
                        return scratch[curve];
                      }

                      // What `spec`, counted from the voice's start, adds `frames` after the
                      // chunk's first; found every ModulationCurve::kStep frames of its age.
                      void addNoteTerms(const CurveSpec & spec, const VoiceState & voice, int offset, float * values, int frames) const {
                        const double rate = getChannelConfiguration().getAudioOutSampleRate();
                        const double rows_per_frame = 1.0 / chunk_row_samples_;
                        const double now = voice.getAgeFrames(), from = now + offset;
                        auto value = [&](double age) {
                          float sum = 0.0f;
                          for (const auto & term : spec.terms()) {
                            const double per_second = rate / (timedInSeconds(term.source) ? chunk_tempo_samples_ : chunk_row_samples_);
                            const double rows = timedInSeconds(term.source) ? age / rate * per_second : voice.getAgeRows() + (age - now) * rows_per_frame;
                            float wave = sourceValue(term.source, rows, per_second);
                            if (!term.two_sided) wave = 0.5f * (wave + 1.0f);
                            sum += wave * term.depth;
                          }
                          return sum;
                        };
                        constexpr int kStep = ModulationCurve::kStep;
                        double grid = std::floor(from / kStep) * kStep;
                        for (int k = 0; k < frames; grid += kStep) {
                          const float a = value(grid), step = (value(grid + kStep) - a) / kStep;
                          for (; k < frames && from + k < grid + kStep; k++) values[k] += a + step * static_cast<float>(from + k - grid);
                        }
                      }

                      // What differs from note to note: the voice's own pressure and the
                      // sources that restart with it, added to what the track's sources move.
                      void prepareVoice(VoiceState & voice, int frames) override {
                        const float per_sample = std::exp(-1.0f / (kPressureSeconds * static_cast<float>(getChannelConfiguration().getAudioOutSampleRate())));
                        const float from = voice.getSourcePressure(), to = voice.getSourcePressureTarget();
                        voice.advanceSourcePressure(std::pow(per_sample, static_cast<float>(frames)));
                        volume_pressed_ = false;
                        for (size_t c = 0; c < curves_.size(); c++) {
                          if (!voice_curves_.perVoice(c)) continue;
                          const float depth = voice_curves_.pressure[c];
                          const auto & spec = voice_curves_.note[c];
                          if (c == kPitchCurve) {
                            float start = 0.0f, end = 0.0f;
                            if (!spec.empty()) {
                              addNoteTerms(spec, voice, 0, &start, 1);
                              addNoteTerms(spec, voice, frames, &end, 1);
                            }
                            voice.setPitchOffset(chunk_pitch_start_ + start + depth * from, chunk_pitch_end_ + end + depth * voice.getSourcePressure());
                            continue;
                          }
                          float * values = pressedScratch(c).data(frames);
                          // The sources' own volume is applied to the track; only the voice's is here.
                          const float * sources = c == kVolumeCurve ? nullptr : chunk_curves_[c];
                          float pressure = from;
                          for (int k = 0; k < frames; k++) {
                            pressure = to + (pressure - to) * per_sample;
                            values[k] = depth * pressure + (sources ? sources[k] : 0.0f);
                          }
                          if (!spec.empty()) addNoteTerms(spec, voice, 0, values, frames);
                          if (c == kVolumeCurve) {
                            volume_pressed_ = true;
                            pressed_volume_ = values;
                          } else {
                            voice.setModulation(voiceCurveTarget(static_cast<int>(c)), values);
                          }
                        }
                        voice.advanceAge(frames, chunk_row_samples_);
                      }
                      void finishVoice(AudioBuffer & buffer) override {
                        if (volume_pressed_) scaleByDecibels(buffer, pressed_volume_, buffer.numberOfFrames());
                      }

                      // The track's routings as the song has them now.
                      void followRoutings(const RenderContext & context) {
                        auto tracks = context.getTracks();
                        if (!tracks || tracks->generation == routing_generation_) return;
                        routing_generation_ = tracks->generation;
                        auto found = tracks->curves.find(getTrackId());
                        for (size_t i = 0; i < curves_.size(); i++) curves_[i].set(found == tracks->curves.end() ? nullptr : &found->second.voice[i]);
                        voice_curves_ = found == tracks->curves.end() ? TrackCurves{} : found->second;
                      }

                      // Note-on, shared by both a track's pattern-driven note-on (render(frames,
                      // instruments, context)'s pending-events loop above) and live audition
                      // (Player::handlePlaybackControlEvent()'s PLAY_NOTE case, shared by
                      // Kitty-keyboard note entry and Launchpad NOTES/step-grid presses) -
                      // `instrument` is whatever this track's own instrument_id_ resolves to
                      // (the caller already looked it up to reach this class in the first
                      // place). `note_coord` identifies this note event for HashField purposes
                      // (NoteCoordinate.h) - threaded through rather than fixed here since the
                      // two callers build it differently (see each call site's own comment).
                      // `delay`: the frames until it starts, for a note of a chord that follows another.
                      void noteOn(int column, const Track & instrument, Tuning tuning, float velocity, int note_value, const NoteCoordinate & note_coord, int delay = 0) {
                        freezePressure(column); // what is here now is no longer the held note
                        retriggerVoices(column, note_value);

                        // position_.extent < 0 means "not authored on this track" (see
                        // LeafTrack::getExtent()) - resolve it to the assigned
                        // instrument's own family default (Track::getDefaultExtent(), 0 for
                        // anything without one) once, here, before the position ever reaches
                        // playNote()/SoundFontInstrument.
                        auto resolved_position = getPosition();
                        if (note_override_.has_azimuth) resolved_position.azimuth = note_override_.azimuth;
                        if (note_override_.has_extent) resolved_position.extent = note_override_.extent;
                        if (resolved_position.extent < 0.0f) resolved_position.extent = instrument.getDefaultExtent();

                        float detune = note_override_.has_detune ? std::exp2(note_override_.detune_cents / 1200.0f) : 1.0f;
                        // The song's pitch (standard pitch and YUxx/YDxx) comes after every
                        // pitch of the note's own; a voice's later slide ramps are measured from
                        // here (the setPitchRamp() below), so they carry its changes.
                        if (global_cents_ != 0.0) detune *= static_cast<float>(std::exp2(std::clamp(global_cents_, -24000.0, 24000.0) / 1200.0));
                        auto voice = instrument.playNote(getChannelConfiguration(), resolved_position, spatial_mode_, tuning, detune, velocity, note_value, getSends(), note_coord);
                        if (!voice) return; // unresolved instrument: silent
                        chokeExclusiveClasses(*voice);
                        // Later slide ramps (the track's and the song's) are measured from here.
                        double origin = slidePosition(0) + global_cents_;
                        voice->setPitchRamp(origin, origin);
                        voice->setLive(note_override_.live);
                        voice->setFramesToStart(delay);
                        addVoice(column, move(voice));
                        // A later glide in this column is measured from this note.
                        glide_anchors_[column] = {static_cast<double>(getFrequencyFor(tuning, note_value)), note_override_.has_detune ? note_override_.detune_cents : 0.0f};
                        sounding_notes_[column] = {note_value, ownCorrection()};
                      }

                      // noteOn() with a per-note override, as a pattern note's fx gives one.
                      void noteOn(int column, const Track & instrument, Tuning tuning, float velocity, int note_value, const NoteCoordinate & note_coord,
                                  const NoteOverride & note_override, int delay = 0) {
                        note_override_ = note_override;
                        noteOn(column, instrument, tuning, velocity, note_value, note_coord, delay);
                        note_override_ = {};
                      }

                      // Live-audition polyphonic aftertouch (Player::handlePlaybackControlEvent()'s
                      // NOTE_PRESSURE case) - the counterpart to noteOn() above.
                      void notePressure(int column, float velocity) { applyAftertouch(column, velocity); }

                      void applyAftertouch(int column, float aftertouch) {
                        auto it = voices_.find(column);
                        if (it != voices_.end()) {
                          for (auto & voice : it->second)
                            if (voice->isActive()) voice->applyAftertouch(aftertouch);
                        }

                        if (it != voices_.end()) {
                          for (auto & voice : it->second)
                            if (voice->isActive()) voice->setSourcePressure(aftertouch);
                        }

                        // A Track here plays the role a MIDI channel plays on a real
                        // multitimbral synth - so this column's own poly pressure also feeds
                        // the track-wide channel-pressure value (broadcastChannelPressure()),
                        // derived as the max across every currently-held column so a held
                        // chord gets one shared vibrato/filter depth rather than uneven
                        // per-note wobble.
                        column_pressure_[column] = aftertouch;
                        broadcastChannelPressure();
                      }

                      // Recomputes the max of every currently-held column's poly pressure and
                      // pushes it to every active voice in every column (not just the column
                      // that changed) - see applyAftertouch() above. Also called from
                      // stopVoices()/stopAllVoices() overrides below, since releasing a column
                      // can lower the max for the notes still held.
                      void broadcastChannelPressure() {
                        float max_pressure = 0.0f;
                        for (auto & [column, pressure] : column_pressure_) {
                          max_pressure = std::max(max_pressure, pressure);
                        }
                        pushChannelPressureToVoices(max_pressure);
                      }

                      // Real MIDI/hardware channel pressure (as opposed to the per-note poly
                      // pressure aggregated into a channel-pressure-equivalent by
                      // broadcastChannelPressure() above) - applied directly, with no column
                      // bookkeeping, since the source already reports a single track-wide
                      // value rather than something that needs a per-column max. Deliberately
                      // does not touch column_pressure_, so it can't be stale-overwritten by
                      // a later broadcastChannelPressure() call from an unrelated poly-pressure
                      // column update - the two input kinds are mutually exclusive on real
                      // hardware (see LaunchpadChannelPressureEvent), so this simple
                      // last-write-wins is never actually contended in practice.
                      void applyRealChannelPressure(float pressure) {
                        for (auto & [column, voices] : voices_)
                          for (auto & voice : voices) voice->setSourcePressure(pressure);
                        pushChannelPressureToVoices(pressure);
                      }

                      // LeafTrackState::stopVoices()'s own voice release, plus this class's own
                      // pressure bookkeeping on top - without this, a hard-pressed note's stale
                      // pressure would keep inflating the max (broadcastChannelPressure())
                      // after it releases and a new, softer note starts. SampleTrackState has
                      // no equivalent need (no column_pressure_ concept at all), so this stays
                      // here rather than on the shared base.
                      void stopVoices(int column, int lift = constants::NEUTRAL_VELOCITY) {
                        freezePressure(column);
                        LeafTrackState::stopVoices(column, lift);
                        column_pressure_.erase(column);
                        broadcastChannelPressure();
                      }

                      // Ends live-audition note `column` (Player::handlePlaybackControlEvent()'s
                      // STOP_NOTE case, shared by Kitty-keyboard note entry and Launchpad
                      // NOTES/step-grid presses).
                      void noteOff(int column, int lift = constants::NEUTRAL_VELOCITY) { stopVoices(column, lift); }

                      // LeafTrackState::stopAllVoices()'s own whole-track release, plus this
                      // class's own pressure bookkeeping on top (see stopVoices() above for why
                      // that stays here rather than on the shared base).
                      void stopAllVoices() override {
                        for (auto & [column, voices] : voices_) freezePressure(column);
                        LeafTrackState::stopAllVoices();
                        column_pressure_.clear();
                        broadcastChannelPressure();
                      }

                      void freezePressure(int column) {
                        auto it = voices_.find(column);
                        if (it != voices_.end())
                          for (auto & voice : it->second) voice->freezeSourcePressure();
                      }

                      // Identity-based retrigger cutoff: a new note-on whose identity (31-EDO
                      // step for pitched tracks, MIDI note number for percussion - already
                      // resolved into `note_value` by the caller; see TrackEvent::getNoteValue()/
                      // PlaybackControlEvent's midi_note parameter) exactly matches a
                      // still-sounding voice anywhere in this track gets that prior voice
                      // fast-released (VoiceState::fastRelease() - a short ~10ms release via
                      // the existing envelope machinery, never a hard cut) rather than left to
                      // ring out its full authored SF2 release tail, which is what let
                      // long-release GM patches pile up voices under rapid retriggering. It's
                      // masked by the new attack either way, so this is inaudible - the only
                      // effect is reclaiming the voice. Exact integer equality only: a 31-EDO
                      // chord's notes have different values and never self-match.
                      //
                      // A column whose *current* occupant has a different identity still gets
                      // the old natural-release behavior (voice->stopNote(), unchanged) - a
                      // chord note being replaced by a different note should ring out under
                      // the new one, not cut off.
                      //
                      // Scans every column, not just `column`: nothing prevents the same
                      // identity appearing in a different note-column of the same track (a
                      // doubled unison chord note, or two near-simultaneous presses landing in
                      // different chord slots), so a same-identity match can legitimately be
                      // more than one voice - every match is handled, not just the first.
                      void retriggerVoices(int column, int note_value) {
                        for (auto & [col, voices] : voices_) {
                          std::erase_if(voices, [&, here = col == column](const auto & voice) { return voice->isWaiting() && (here || voice->getNoteValue() == note_value); });
                          for (auto & voice : voices) {
                            if (!voice->isActive()) continue;
                            if (voice->getNoteValue() == note_value) {
                              voice->fastRelease();
                            } else if (col == column) {
                              voice->stopNote();
                            }
                          }
                        }

                        // Same reasoning as stopVoices() above - a note being replaced
                        // shouldn't leave its stale pressure inflating the track-wide max.
                        column_pressure_.erase(column);
                        broadcastChannelPressure();
                      }

                      // Distinct from retriggerVoices() above: matches on the new voice's own
                      // SF2 exclusive class (region.group, gen 57 ExclusiveClass), not note
                      // identity - two hi-hat regions choke each other precisely because
                      // they're *different* MIDI keys sharing the *same* class, which
                      // identity-based matching would never catch. VoiceState::
                      // getExclusiveClasses() is empty for every non-SF2 instrument, so this
                      // is a no-op there. Scoped to this whole track (every column, not just
                      // the new note's own), since exclusive-class values are only meaningful
                      // within one preset/instrument, and a track holds exactly one
                      // instrument. Called after the new voice is constructed (needs its own
                      // regions' class set) and before it's added to voices_, so it can never
                      // choke its own sibling regions.
                      //
                      // A voice can legitimately already have been given a normal stopNote()
                      // by retriggerVoices() above (different identity) and then also get
                      // fastRelease()'d here (shared class) - that's correct precedence, not
                      // double-cutting: exclusive-class choke is the stricter rule and should
                      // win over "let it ring" whenever both apply, exactly like a closed
                      // hi-hat choking an open one despite their different pitches. Both
                      // fastRelease() and stopNote() are safe to call more than once on the
                      // same voice (see SoundFontVoice::fastRelease()'s isDone() guard), so
                      // this needs no bookkeeping shared with retriggerVoices().
                      void chokeExclusiveClasses(const VoiceState & new_voice) {
                        auto classes = new_voice.getExclusiveClasses();
                        if (classes.empty()) return;

                        for (auto & [col, voices] : voices_) {
                          for (auto & voice : voices) {
                            if (!voice->isActive()) continue;
                            auto voice_classes = voice->getExclusiveClasses();
                            bool shares_class = std::any_of(classes.begin(), classes.end(), [&](int c) {
                              return std::find(voice_classes.begin(), voice_classes.end(), c) != voice_classes.end();
                            });
                            if (shares_class) voice->fastRelease();
                          }
                        }
                      }

                      // A live glide (a key hammered on): the column's sounding note glides to the note as a 0Gxx row would
                      // make it, `override` carrying the rate. False when nothing sounds in the column.
                      bool glideNote(int column, Tuning tuning, int note_value, const NoteOverride & glide) {
                        note_override_ = glide;
                        const bool started = startGlide(column, tuning, note_value);
                        note_override_ = {};
                        return started;
                      }

                     protected:
                      // Shared by broadcastChannelPressure() (poly-pressure-derived) and
                      // applyRealChannelPressure() (real MIDI channel pressure) above - both
                      // ultimately just push one value to every currently active voice.
                      void pushChannelPressureToVoices(float pressure) {
                        for (auto & [column, voices] : voices_) {
                          for (auto & voice : voices) {
                            if (voice->isActive()) voice->applyChannelPressure(pressure);
                          }
                        }
                      }

                     private:
                      // 0Gxx: points the column's newest sounding voice at the note's pitch, in
                      // cents from the pitch that voice started at. False when none sounds.
                      bool startGlide(int column, Tuning tuning, int note_value) {
                        auto anchor = glide_anchors_.find(column);
                        auto voices = voices_.find(column);
                        if (anchor == glide_anchors_.end() || voices == voices_.end()) return false;
                        VoiceState * target = nullptr;
                        for (auto & voice : voices->second)
                          if (voice->isActive()) target = voice.get();
                        if (!target) return false;
                        const float fine = note_override_.has_detune ? note_override_.detune_cents : 0.0f;
                        const double cents = 1200.0 * std::log2(static_cast<double>(getFrequencyFor(tuning, note_value)) / anchor->second.hz) + static_cast<double>(fine - anchor->second.fine_cents);
                        target->setPitchGlideTarget(cents);
                        sounding_notes_[column] = {note_value, ownCorrection()}; // the pitch it is going to
                        glide_in_use_ = true;
                        setGlideRate(column, {column, note_override_.glide_cents_per_frame, note_override_.glide_frames, note_override_.glide_instant});
                        return true;
                      }

                      // A column's glide rate from now on; an instant one lands the column's
                      // voices on their targets at once.
                      void setGlideRate(int column, const RenderContext::PitchGlide & glide) {
                        glide_rates_[column] = {glide.cents_per_frame, glide.frames, glide.instant};
                        if (!glide.instant) return;
                        auto voices = voices_.find(column);
                        if (voices == voices_.end()) return;
                        for (auto & voice : voices->second)
                          if (voice->isActive()) voice->jumpPitchGlide();
                      }

                      // Moves every voice toward its glide target for the coming chunk (the row's
                      // rate while a 0Gxx row runs, else holding), and ends the bookkeeping once
                      // nothing sounds.
                      void advancePitchGlides(int frames) {
                        if (!glide_in_use_) return;
                        bool any = false;
                        for (auto & [column, voices] : voices_) {
                          auto found = glide_rates_.find(column);
                          const bool running = found != glide_rates_.end() && found->second.frames_left > 0 && !found->second.instant;
                          const double rate = running ? static_cast<double>(found->second.cents_per_frame) : 0.0;
                          for (auto & voice : voices) {
                            if (!voice->isActive()) continue;
                            voice->advancePitchGlide(rate, frames);
                            any = true;
                          }
                        }
                        for (auto & [column, rate] : glide_rates_) rate.frames_left = std::max(0, rate.frames_left - frames);
                        if (!any) glide_in_use_ = false;
                      }

                      // The column's newest sounding voice, or none.
                      VoiceState * soundingVoice(int column) {
                        auto voices = voices_.find(column);
                        if (voices == voices_.end()) return nullptr;
                        VoiceState * newest = nullptr;
                        for (auto & voice : voices->second)
                          if (voice->isActive()) newest = voice.get();
                        return newest;
                      }

                      // 0Hxx: aims the column's newest sounding voice at the overtones its
                      // note shares with this one (SharedOvertones.h). Its pitch stays.
                      // False when none sounds, or on a track with no pitch.
                      bool startOvertoneGlide(int column, Tuning tuning, int note_value, const just_intonation::ScaleCorrections & scale) {
                        if (tuning == Tuning::PERCUSSION) return false;
                        auto sounding = sounding_notes_.find(column);
                        VoiceState * target = soundingVoice(column);
                        if (sounding == sounding_notes_.end() || !target) return false;
                        target->setOvertoneTarget(shared_overtones::step(scale, edoStepsFor(tuning), sounding->second.value, note_value, sounding->second.correction, ownCorrection()));
                        overtone_in_use_ = true;
                        setOvertoneRate(column, {column, note_override_.overtone_per_frame, note_override_.overtone_frames, note_override_.overtone_instant});
                        return true;
                      }

                      // A column's overtone glide rate from now on; an instant one lands the
                      // column's voices on their targets at once.
                      void setOvertoneRate(int column, const RenderContext::PitchGlide & glide) {
                        overtone_rates_[column] = {glide.cents_per_frame, glide.frames, glide.instant};
                        if (!glide.instant) return;
                        auto voices = voices_.find(column);
                        if (voices == voices_.end()) return;
                        for (auto & voice : voices->second)
                          if (voice->isActive()) voice->jumpOvertoneGlide();
                      }

                      // Moves every voice's profile for the coming chunk (the row's rate while a
                      // 0Hxx row runs, else holding), as advancePitchGlides() does the pitch.
                      void advanceOvertoneGlides(int frames) {
                        if (!overtone_in_use_) return;
                        bool any = false;
                        for (auto & [column, voices] : voices_) {
                          auto found = overtone_rates_.find(column);
                          const bool running = found != overtone_rates_.end() && found->second.frames_left > 0 && !found->second.instant;
                          const double rate = running ? static_cast<double>(found->second.cents_per_frame) : 0.0;
                          for (auto & voice : voices) {
                            if (!voice->isActive()) continue;
                            voice->advanceOvertoneGlide(rate, frames);
                            any = true;
                          }
                        }
                        for (auto & [column, rate] : overtone_rates_) rate.frames_left = std::max(0, rate.frames_left - frames);
                        if (!any) overtone_in_use_ = false;
                      }

                      struct GlideAnchor {
                        double hz;
                        float fine_cents;
                      };
                      std::unordered_map<int, GlideAnchor> glide_anchors_; // per column: the note its newest voice began on
                      struct GlideRate {
                        float cents_per_frame = 0.0f;
                        int frames_left = 0;
                        bool instant = false;
                      };
                      std::unordered_map<int, GlideRate> glide_rates_; // per column: how its glide moves, while its row lasts
                      // 0Hxx's the same way; cents_per_frame holds the share of the whole change.
                      std::unordered_map<int, GlideRate> overtone_rates_;
                      bool overtone_in_use_ = false;
                      // Per column: the note whose pitch its newest voice sounds (or glides to).
                      struct SoundingNote {
                        int value = 0;
                        std::optional<double> correction;
                      };
                      // The correction the note being started is written with.
                      std::optional<double> ownCorrection() const { return note_override_.has_detune ? std::optional<double>(note_override_.detune_cents) : std::nullopt; }
                      std::unordered_map<int, SoundingNote> sounding_notes_;
                      bool glide_in_use_ = false;

                      // The slide position (cents) `extra` frames into the coming chunk: the
                      // finished slides' amounts plus each running one's share by its absolute
                      // place in its row.
                      double slidePosition(int extra) const {
                        double cents = completed_slide_cents_;
                        for (auto & slide : pitch_slides_) {
                          int elapsed = std::min(slide.elapsed + extra, slide.length);
                          cents += slide.cents * static_cast<double>(elapsed) / static_cast<double>(slide.length);
                        }
                        return cents;
                      }

                      // Hands each sounding voice the slide position at the chunk's first and
                      // last sample (the end being the next chunk's start), the song's pitch
                      // (`global_start`/`global_end`, cents) added, then moves on.
                      void advancePitchSlides(int frames, double global_start, double global_end) {
                        const bool active = !pitch_slides_.empty() || global_end != 0.0;
                        if (active || slide_ramp_pending_ || global_start != 0.0) {
                          double start = slidePosition(0) + global_start, end = slidePosition(frames) + global_end;
                          for (auto & [column, voices] : voices_) {
                            for (auto & voice : voices)
                              if (voice->isActive()) voice->setPitchRamp(start, end);
                          }
                        }
                        slide_ramp_pending_ = active;
                        for (auto & slide : pitch_slides_) slide.elapsed += frames;
                        for (auto & slide : pitch_slides_)
                          if (slide.elapsed >= slide.length) completed_slide_cents_ += slide.cents;
                        pitch_slides_.erase(std::remove_if(pitch_slides_.begin(), pitch_slides_.end(), [](const PitchSlideRamp & s) { return s.elapsed >= s.length; }), pitch_slides_.end());
                      }

                      struct PitchSlideRamp {
                        double cents;
                        int length;
                        int elapsed;
                      };
                      std::vector<PitchSlideRamp> pitch_slides_;
                      double completed_slide_cents_ = 0.0;
                      double global_cents_ = 0.0;       // the song's pitch (RenderContext::globalPitchCents()) where rendering is
                      int slide_epoch_ = 0;             // the transport epoch the slides were last checked against
                      bool slide_ramp_pending_ = false; // the last chunk had a slide running: voices still hold its end

                      int instrument_id_;
                      SpatialMode spatial_mode_ = SpatialMode::AUTO;
                      // The row's 0Vxy and 0Txy, and whether the voices hold a pitch offset.
                      WobbleState vibrato_, tremolo_;
                      bool pitch_offset_set_ = false;
                      // The parameters its routings move, and which voices were last given a curve.
                      std::array<ModulationCurve, kVoiceCurves> curves_;
                      TrackCurves voice_curves_; // what of it is per voice: the pressure and `note`
                      // What prepareVoice() hands the voice, and what of the chunk it starts from.
                      const float * pressed_volume_ = nullptr;
                      std::array<const float *, kVoiceCurves> chunk_curves_{};
                      double chunk_pitch_start_ = 0.0, chunk_pitch_end_ = 0.0;
                      bool volume_pressed_ = false;
                      int chunk_row_samples_ = 1, chunk_tempo_samples_ = 1;
                      uint64_t routing_generation_ = 0;
                      std::array<bool, kVoiceCurves> modulating_{};
                      std::unordered_map<int, float> column_pressure_;
                      // The note being started by render() right now, for noteOn() to read.
                      NoteOverride note_override_;
                    };

#endif
