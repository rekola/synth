#ifndef _COMMAND_H_
#define _COMMAND_H_

#include "SendFader.h"
#include "../util/digit.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <cassert>

class Command {
 public:
  Command() = default;

  // Convenience for trusted callers (tests, and any other in-code string
  // literal) - setData() below is the fallible sibling for untrusted input
  // (Song::open(), loading a <command> element from a possibly hand-
  // edited/corrupted file), which needs to actually detect and react to
  // malformed data rather than have it silently become "----". A malformed
  // literal here asserts (a programmer typo, not runtime input); in a
  // Release build (assert compiled out) this Command is simply left
  // default-initialized to "----" instead, same fallback setData() itself
  // leaves in place on failure.
  Command(std::string_view values) {
    bool ok = setData(values);
    assert(ok);
    (void)ok; // otherwise unused in a Release build, where assert() is a no-op
  }

  // Parses `values` (exactly 4 characters) into this Command, character by
  // character through updateData() - same validation as live typed entry,
  // so data loaded from a file is held to exactly the same rules as data
  // typed through the UI, one authoritative definition of "valid" rather
  // than a second copy that could drift. Returns whether every character
  // was accepted; on failure this Command is left entirely unmodified
  // (not partially applied), so a caller can tell "malformed" apart from
  // "successfully parsed" and react accordingly (Song::open() rejects the
  // whole file rather than silently loading a "----" it never contained).
  bool setData(std::string_view values) {
    if (values.size() != 4) return false;
    Command parsed;
    for (int i = 0; i < 4; i++) {
      if (!parsed.updateData(i, values[static_cast<size_t>(i)])) return false;
    }
    *this = parsed;
    return true;
  }

  // Validates and stores a single raw InputEvent::getId() codepoint into
  // values_[i], reporting whether it was accepted so the caller (only
  // PatternEditor::keyDown()'s ColumnType::TRACK_FX branch) doesn't need
  // to separately pre-classify input.getId() before attempting this -
  // there's exactly one authoritative definition of "valid", here, not one
  // in the caller and a second one duplicated/drifting inside this class.
  // Column 0/1 (docs/commands.md's two-character mnemonic - ZB, ZT, 0U,
  // 0D, 0G, 0V, 0I, 0O, 0T, 0L, 0F, 0M, 0P, YM, YA, YB, YL, YR, YZ, YU, YD, YG)
  // accepts [A-Za-z0-9-]; column 2/3 (the hex argument) accepts the
  // narrower [A-Fa-f0-9-]. Column 0 is 'Z' (a global command, not scoped
  // to any one track/device - ZBxx pattern break, ZTxx tempo), 'Y' (this
  // engine's own reserved namespace - see isVolumeGlide()'s own comment),
  // or a leaf-track chain-position digit or letter (0-9, then A-X), always
  // '0' today (no addressable per-track device chain exists yet for any
  // other to target) - see updateData()'s own '-'-as-'0' handling below. Letters
  // normalize to uppercase ASCII on storage, same as a typed command
  // always has (a codepoint outside ASCII, e.g. a fullwidth Latin letter,
  // is simply invalid here - unlike digit()'s own fullwidth handling,
  // which is for *interpreting* an already-stored hex digit, not for
  // command *entry*).
  // Explicit range checks rather than <cctype>'s toupper()/isalnum() -
  // same UB reasoning digit()'s own comment gives: a codepoint isn't
  // guaranteed representable as unsigned char/EOF, which their contract
  // requires.
  bool updateData(int i, int32_t codepoint) {
    if (i < 0 || i >= 4) return false;
    if (codepoint >= 'a' && codepoint <= 'z') codepoint -= 'a' - 'A'; // normalize once, up front, rather than testing lowercase separately below
    if (!acceptsCharacter(i, codepoint)) return false;
    // Every column *other* than 0 still stores a literal '-' when typed -
    // that's this class's own "not set" placeholder (values_'s
    // default-constructed value, isDefined()'s own check), unaffected by
    // column 0's own '-'-as-'0' normalization above.
    values_[i] = (i == 0 && codepoint == '-') ? '0' : static_cast<char>(codepoint);
    return true;
  }

  // The one definition of which (uppercase) characters a column may hold:
  // column 0 the device index - a digit or a letter, 'Z' (a global command)
  // and 'Y' (this engine's own reserved namespace, see isVolumeGlide()) among
  // them, '-' a typed synonym for '0'; column 1 the full mnemonic alphabet;
  // columns 2/3 the hex argument. '-' is "not set" in all of them.
  static bool acceptsCharacter(int i, int32_t codepoint) {
    if (codepoint == '-' || (codepoint >= '0' && codepoint <= '9')) return true;
    return codepoint >= 'A' && codepoint <= (i < 2 ? 'Z' : 'F');
  }

  bool isDefined() const { return values_[0] != '-' || values_[1] != '-' || values_[2] != '-' || values_[3] != '-'; }

  // Whether playback understands this command: an unset one is valid (nothing
  // to do); a set one needs a mnemonic from docs/commands.md and every
  // column filled in (ZTxx below the minimum tempo is not valid either).
  // Whatever is stored passed acceptsCharacter() already, so an argument
  // that is not '-' is a hex digit. Invalid commands are shown in red and
  // skipped.
  bool isValid() const {
    if (!isDefined()) return true;
    if (values_[1] == '-' || values_[2] == '-' || values_[3] == '-') return false;
    if (values_[0] == 'Z') return isPatternBreak() || (isTempoSet() && getTempoBpm() > 0);
    if (values_[0] == 'Y') return std::string_view("MABZLRUDG").find(values_[1]) != std::string_view::npos;
    return values_[0] == '0' && std::string_view("UDGHRPWLVT").find(values_[1]) != std::string_view::npos;
  }

  // ZBxx ("Z" being the group every native/global command not tied to a
  // specific per-note effect lives under) - pattern break: once this row
  // ends, jump to row `xx` (getBreakRow() below) of the next bar instead of
  // playing on. See docs/commands.md.
  bool isPatternBreak() const { return values_[0] == 'Z' && values_[1] == 'B'; }

  // ZBxx's row within the next bar (values_[2..3], 2 hex digits, 0-255) -
  // a non-hex character parses as digit 0 rather than being rejected
  // (digit() returns -1 for those): typed entry validates columns 2/3 up
  // front, but a Command loaded via the string_view constructor from a
  // hand-edited XML file bypasses that.
  int getBreakRow() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    return (hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo);
  }

  // ZTxx - set the tempo to `xx` BPM (hex) from this row on. Below 20 (32
  // BPM) it does nothing. See docs/commands.md.
  bool isTempoSet() const { return values_[0] == 'Z' && values_[1] == 'T'; }
  static constexpr int kMinTempoBpm = 0x20;
  // The BPM ZTxx sets, 0 for one below kMinTempoBpm.
  int getTempoBpm() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    int bpm = (hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo);
    return bpm >= kMinTempoBpm ? bpm : 0;
  }

  // YLxx/YRxx - slide azimuth left/right: nudge the track's azimuth
  // (and, unlike a plain track-azimuth change, every currently-sounding
  // voice's own position too - see InstrumentTrackState::
  // adjustAzimuth()) by `xx` degrees per tick, for as long as this row
  // lasts (constants::TICKS_PER_ROW ticks/row - see SongState::
  // scheduleAzimuthSlide()). Column 0 is 'Y' (see updateData()'s own
  // comment). See docs/commands.md's own Source column for where "L"/
  // "R" came from.
  bool isAzimuthSlide() const {
    return values_[0] == 'Y' && (values_[1] == 'L' || values_[1] == 'R');
  }

  // Signed degrees-per-tick for isAzimuthSlide() (values_[2..3], 2 hex
  // digits, 0-255) - negative for left (YLxx), positive for right (YRxx).
  // A non-hex character parses as digit 0 rather than being rejected
  // (digit() returns -1 for those): typed entry validates columns 2/3 up
  // front, but a Command loaded via the string_view constructor from a
  // hand-edited XML file bypasses that.
  float getAzimuthSlidePerTick() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    float magnitude = static_cast<float>((hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo));
    return values_[1] == 'L' ? -magnitude : magnitude;
  }

  // 0Uxx/0Dxx - slide pitch up/down by `xx` sixteenths of one scale step of
  // the song's tuning, spread over the row. 00 repeats the track's last
  // amount, U and D sharing it (getPitchSlideCode()).
  bool isPitchSlide() const { return values_[0] == '0' && (values_[1] == 'U' || values_[1] == 'D'); }
  // YUxx/YDxx - the same slide for the whole song's pitch, every track at
  // once; its memory is the song's.
  bool isGlobalPitchSlide() const { return values_[0] == 'Y' && (values_[1] == 'U' || values_[1] == 'D'); }
  // The slide's `xx` (0 = repeat the remembered amount), and its direction.
  int getPitchSlideCode() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    return (hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo);
  }
  bool isPitchSlideDown() const { return values_[1] == 'D'; }
  // Signed scale steps (positive up) for isPitchSlide().
  float getPitchSlideSteps() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    float magnitude = static_cast<float>((hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo)) / 16.0f;
    return values_[1] == 'D' ? -magnitude : magnitude;
  }

  // 0Gxx - glide the sounding note of a column to the note on this row (which
  // is not retriggered) by `xx` sixteenths of a scale step per row; FF is
  // instant. Like the slides it has no memory: it moves only on rows that
  // carry it.
  bool isPitchGlide() const { return values_[0] == '0' && values_[1] == 'G'; }
  int getPitchGlideCode() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    return (hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo);
  }
  float getPitchGlideSteps() const { return static_cast<float>(getPitchGlideCode()) / 16.0f; }
  bool isPitchGlideInstant() const { return getPitchGlideCode() == 0xFF; }

  // YGxx: explicit duration legato for all note targets on this track's
  // row. No rate memory: YG00 is instant and positive codes are wall time.
  bool isDurationPitchGlide() const { return values_[0] == 'Y' && values_[1] == 'G'; }
  int getDurationPitchGlideCode() const { return getPitchGlideCode(); }

  // 0Hxx - glide the overtone profile of a column's sounding note toward the
  // overtones it shares with the note on this row, which is not retriggered;
  // its pitch stays. `xx` is the sixteenths of the whole change made per
  // row; FF is instant. Timed like 0Gxx: it moves only on rows that carry it.
  bool isOvertoneGlide() const { return values_[0] == '0' && values_[1] == 'H'; }
  int getOvertoneGlideCode() const { return getPitchGlideCode(); }
  bool isOvertoneGlideInstant() const { return getOvertoneGlideCode() == 0xFF; }

  // 0Vxy vibrato, 0Txy tremolo: `x` cycles in 16 rows, `y` the depth. A 0 in
  // either keeps what the run of rows had before. They act only on rows that
  // carry them.
  bool isVibrato() const { return values_[0] == '0' && values_[1] == 'V'; }
  bool isTremolo() const { return values_[0] == '0' && values_[1] == 'T'; }
  int getWobbleSpeed() const { auto d = digit(values_[2], 16); return d < 0 ? 0 : d; }
  int getWobbleDepth() const { auto d = digit(values_[3], 16); return d < 0 ? 0 : d; }

  // 0Rxy - retrigger the track's most recently played note every `y` ticks
  // (constants::TICKS_PER_ROW per row) for the rest of this row, changing
  // its velocity by `x` at each retrigger. `y` = 0 retriggers nothing.
  bool isRetrigger() const { return values_[0] == '0' && values_[1] == 'R'; }
  int getRetriggerVolumeCode() const { auto d = digit(values_[2], 16); return d < 0 ? 0 : d; }
  int getRetriggerIntervalTicks() const { auto d = digit(values_[3], 16); return d < 0 ? 0 : d; }

  // Velocity (0..1) of the next retrigger: `base` is the note's original
  // velocity, `current` the previous retrigger's. Codes 1-5/9-D lower/raise
  // the base by a fixed 3/6/12/25/50% (of full scale, the same every
  // retrigger); 6/7/E/F compound on `current` (x2/3, x1/2, x3/2, x2); 0
  // and 8 leave it unchanged.
  static float retriggerVelocityStep(float base, float current, int code) {
    static const float kOffsets[] = { 0.03125f, 0.0625f, 0.125f, 0.25f, 0.5f };
    float v = current;
    switch (code & 15) {
    case 1: case 2: case 3: case 4: case 5: v = base - kOffsets[(code & 15) - 1]; break;
    case 6: v = current * (2.0f / 3.0f); break;
    case 7: v = current * 0.5f; break;
    case 9: case 10: case 11: case 12: case 13: v = base + kOffsets[(code & 15) - 9]; break;
    case 14: v = current * 1.5f; break;
    case 15: v = current * 2.0f; break;
    default: break;
    }
    return std::min(std::max(v, 0.0f), 1.0f);
  }

  // 0Pxx - set azimuth to an absolute position, unlike YLxx/YRxx's own
  // relative nudge (the same Slide-vs-Set distinction as 0Lxx has
  // against them). A real, deliberate limitation: `xx` only reaches
  // half this engine's own full 360-degree azimuth range (-90 at 00
  // through +90 at FF, i.e. the front hemisphere only - a left-right
  // stereo-pan metaphor has no "behind" to reach in the first place) -
  // this command simply can't address a "behind" position the way
  // YLxx/YRxx's own relative slides eventually can by accumulating past
  // +-90 over several rows. See docs/commands.md's own Source column for
  // where "P" and this encoding came from.
  bool isAzimuthSet() const { return values_[0] == '0' && values_[1] == 'P'; }

  // xx (0-255, permissive 2-hex-digit parsing) maps linearly from -90
  // degrees at 00 through +90 at FF - see isAzimuthSet()'s own comment on
  // the half-circle limitation this encoding has.
  float getAzimuthSetDegrees() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    auto magnitude = static_cast<float>((hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo));
    return -90.0f + (magnitude / 255.0f) * 180.0f;
  }

  // 0Wxx - set the ambisonic extent (the source's physical half-width) to an
  // absolute size: `xx` (0-255) maps linearly from 0 m (a point source) at
  // 00 up to kMaxExtentMeters at FF. A track's command sets it for the notes
  // that start after it; a note's own fx (Note::getFx()) sets it for that
  // note alone.
  static constexpr float kMaxExtentMeters = 8.0f;
  bool isExtentSet() const { return values_[0] == '0' && values_[1] == 'W'; }
  float getExtentSetMeters() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    auto magnitude = static_cast<float>((hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo));
    return magnitude / 255.0f * kMaxExtentMeters;
  }

  // 0Lxx - set Volume (Send Main) to an absolute
  // level, unlike the slide commands above's own per-row relative nudge:
  // this is what a live-recorded fader move needs (the fader was *at*
  // this value at this moment, not "moved by some delta since whenever
  // the last one landed"), and what hand-typing an exact level directly
  // is naturally shaped like too. Column 0 is this engine's own
  // leaf-track chain-position digit (see updateData()'s own comment) -
  // always '0'. See docs/commands.md's own Source column for where "L"
  // came from.
  bool isVolumeSet() const { return values_[0] == '0' && values_[1] == 'L'; }

  // xx (0-255, permissive 2-hex-digit
  // parsing, same as getAzimuthSlidePerTick())
  // maps linearly in dB from -80dB (perceptually silent - not a true
  // hard-off floor like a fader's own bottom position, but close enough
  // that the distinction is inaudible) up to 0dB/unity at 255 - a finer,
  // self-contained curve deliberately independent of any one controller's
  // own coarser row grid (e.g. LaunchpadManager::sendRowToDb()'s 8-step
  // one), since a Command's own resolution isn't tied to how many rows
  // any particular hardware fader happens to have. Returns linear gain
  // directly (LeafTrackState::setSendMain()/setSendA()/setSendB()'s own
  // argument type), not dB - there's no other consumer that would want
  // the dB value itself.
  float getSendSetLinear() const {
    auto hi = digit(values_[2], 16), lo = digit(values_[3], 16);
    auto magnitude = static_cast<float>((hi < 0 ? 0 : hi) * 16 + (lo < 0 ? 0 : lo));
    float db = -80.0f + (magnitude / 255.0f) * 80.0f;
    return powf(10.0f, db * 0.05f);
  }

  // The inverse of getSendSetLinear() - builds a real 0Lxx
  // Command encoding `linear` (clamped into the representable -80..0dB
  // range first, same floor getSendSetLinear() itself decodes down to).
  // What live-recording a Launchpad fader move needs: capturing the
  // exact live value LeafTrackState::setSendMain()/etc. was just called
  // with, in the same units and curve a hand-typed 0Lxx
  // already round-trips through, not a second, independently-tuned
  // encoding.
  static Command volumeSet(float linear) { return makeSendSet('L', linear); }

  // YMxy/YAxy/YBxy - Volume (Send Main)/Send A/Send B's own equivalent of
  // 0Lxx above, but carrying a glide duration alongside the
  // target rather than an instant set: what a live-recorded Launchpad
  // fader move actually needs to reproduce the glide it performed, not
  // just where it ended up. `x` (values_[2]) is the target - the same
  // linear-in-dB curve as 0Lxx, just nibble (0-15) instead of
  // byte resolution; `y` (values_[3]) is the glide's own duration, real
  // (wall-clock) seconds, unaffected by tempo - a fader press's own
  // velocity-driven speed has nothing to do with it. Column 0 is 'Y' (see
  // updateData()'s own comment), not the leaf-track chain-position digit
  // 0Lxx/etc. use. See docs/commands.md's own "Recorded fader-glide
  // commands" section for the full encoding/rationale.
  bool isVolumeGlide() const { return values_[0] == 'Y' && values_[1] == 'M'; }
  bool isSendAGlide() const { return values_[0] == 'Y' && values_[1] == 'A'; }
  bool isSendBGlide() const { return values_[0] == 'Y' && values_[1] == 'B'; }

  // x (values_[2], one hex digit - a non-hex character parses as 0, same
  // as digit()'s own contract) is a send position (SendFader.h): 0 off, 1..15
  // from -42 dB in 3 dB steps up to unity. Returns dB directly, not linear
  // gain (unlike getSendSetLinear()) - LeafTrackState::glideSendMain()/A()/B(),
  // the consumer here, interpolates in dB (see that class's own comment for
  // why), so this skips a pointless dB->linear->dB round trip.
  float getGlideTargetDb() const {
    auto x = digit(values_[2], 16);
    return sendPositionToDb(x < 0 ? 0 : x);
  }

  // y (values_[3], one hex digit, same permissive parsing) maps
  // exponentially in real seconds from kMinFaderRampSeconds at 0 up to
  // kMaxFaderRampSeconds at 15 - the exact range a live Launchpad press's
  // own velocity-scaled duration already scales into
  // (LaunchpadManager::faderGlideDurationSeconds()), so a recorded move
  // reads on the same real-time scale a live one does. Exponential so
  // both a near-instant move and a slow fade keep useful resolution.
  float getGlideDurationSeconds() const {
    auto y = digit(values_[3], 16);
    float step = static_cast<float>(y < 0 ? 0 : y);
    return kMinGlideSeconds * std::pow(kMaxGlideSeconds / kMinGlideSeconds, step / 15.0f);
  }

  // The inverse of getGlideTargetDb()/getGlideDurationSeconds() -
  // captures exactly what a Launchpad fader press just told the live
  // engine to do (LeafTrackState::glideSendMain()/etc.'s own target_db/
  // duration_seconds arguments), so a played-back YMxy/YAxy/YBxy
  // reproduces that same press, not a re-derived approximation of it.
  static Command volumeGlide(float target_db, float duration_seconds) { return makeGlideSet('M', target_db, duration_seconds); }
  static Command sendAGlide(float target_db, float duration_seconds) { return makeGlideSet('A', target_db, duration_seconds); }
  static Command sendBGlide(float target_db, float duration_seconds) { return makeGlideSet('B', target_db, duration_seconds); }

  // YZxy - azimuth's own equivalent of YMxy/YAxy/YBxy: an absolute target
  // with an explicit glide duration, what a live-recorded Launchpad Pan
  // press needs to reproduce the glide it performed. Not "YPxy" - 0Pxx's
  // own `xx` only reaches half the circle (isAzimuthSet()'s own comment on
  // why, a real inherited limitation there), which would throw away
  // exactly the range a Pan press can actually reach; `x` here instead
  // spans the *full* circle. `Z` for a**Z**imuth. Column 0 is 'Y' (see
  // updateData()'s own comment).
  bool isAzimuthGlide() const { return values_[0] == 'Y' && values_[1] == 'Z'; }

  // x (values_[2], one hex digit) maps across the full circle in 16 steps
  // of 22.5 degrees, -180 degrees at 0 through 0 (front) at 8 up to
  // +157.5 at 15 - +180 is the same direction as -180, so it isn't given
  // a step of its own. Every multiple of 22.5 (the Launchpad Pan pads'
  // own step) is exactly representable.
  float getAzimuthGlideTargetDegrees() const {
    auto x = digit(values_[2], 16);
    float step = static_cast<float>(x < 0 ? 0 : x);
    return step * 22.5f - 180.0f;
  }

  // The inverse of getAzimuthGlideTargetDegrees() - `duration_seconds`
  // shares getGlideDurationSeconds()'s own nibble encoding (values_[3]
  // isn't specific to any one of YMxy/YAxy/YBxy/YZxy, so that decoder
  // already works here unchanged).
  static Command azimuthGlide(float target_degrees, float duration_seconds) { return makeAzimuthGlideSet(target_degrees, duration_seconds); }

  const char * data() const { return &(values_[0]); }

 private:
  // volumeSet()'s own builder - `letter` is
  // 'L', `linear` is clamped into [0dB-floor..unity] before
  // encoding (a value already out of that range, e.g. slightly above
  // unity from a plugin's own headroom, would otherwise silently wrap
  // into an unrelated magnitude via the plain float-to-int truncation
  // below - clamping first is what getSendSetLinear()'s own asymmetric
  // "at most 0dB" ceiling already implies is the representable range).
  static Command makeSendSet(char letter, float linear) {
    float db = linear <= 0.00001f ? -80.0f : 20.0f * log10f(linear);
    if (db < -80.0f) db = -80.0f;
    if (db > 0.0f) db = 0.0f;
    int magnitude = static_cast<int>(lround((db + 80.0f) / 80.0f * 255.0f));
    Command c;
    c.values_[0] = '0';
    c.values_[1] = letter;
    c.values_[2] = kHexDigits[(magnitude >> 4) & 0xF];
    c.values_[3] = kHexDigits[magnitude & 0xF];
    return c;
  }

  // volumeGlide()/sendAGlide()/sendBGlide()'s own shared builder -
  // `letter` is 'M'/'A'/'B', `target_db` rounded to the nearest send position,
  // `duration_seconds` clamped into [kMinGlideSeconds, kMaxGlideSeconds]
  // before mapping into its own nibble.
  static Command makeGlideSet(char letter, float target_db, float duration_seconds) {
    int target_nibble = sendDbToPosition(target_db);
    float duration = duration_seconds;
    if (duration < kMinGlideSeconds) duration = kMinGlideSeconds;
    if (duration > kMaxGlideSeconds) duration = kMaxGlideSeconds;
    int duration_nibble = static_cast<int>(lround(std::log(duration / kMinGlideSeconds) / std::log(kMaxGlideSeconds / kMinGlideSeconds) * 15.0f));
    Command c;
    c.values_[0] = 'Y';
    c.values_[1] = letter;
    c.values_[2] = kHexDigits[target_nibble & 0xF];
    c.values_[3] = kHexDigits[duration_nibble & 0xF];
    return c;
  }

  // azimuthGlide()'s own builder - same duration-nibble encoding
  // makeGlideSet() uses, but `target_degrees` wrapped into (-180,180]
  // first (a raw fmodf, not a clamp - unlike a dB target, degrees are
  // circular, so a value outside that range means "the same direction,
  // taken the long way round" rather than "out of representable range")
  // before mapping across the full circle in 22.5 degree steps.
  static Command makeAzimuthGlideSet(float target_degrees, float duration_seconds) {
    float wrapped = fmodf(target_degrees + 180.0f, 360.0f);
    if (wrapped < 0.0f) wrapped += 360.0f;
    wrapped -= 180.0f; // now in [-180, 180)
    int target_nibble = static_cast<int>(lround((wrapped + 180.0f) / 22.5f)) % 16;
    float duration = duration_seconds;
    if (duration < kMinGlideSeconds) duration = kMinGlideSeconds;
    if (duration > kMaxGlideSeconds) duration = kMaxGlideSeconds;
    int duration_nibble = static_cast<int>(lround(std::log(duration / kMinGlideSeconds) / std::log(kMaxGlideSeconds / kMinGlideSeconds) * 15.0f));
    Command c;
    c.values_[0] = 'Y';
    c.values_[1] = 'Z';
    c.values_[2] = kHexDigits[target_nibble & 0xF];
    c.values_[3] = kHexDigits[duration_nibble & 0xF];
    return c;
  }

  static constexpr char kHexDigits[] = "0123456789ABCDEF";

  // Deliberately duplicated, not shared with LaunchpadManager.cpp's own
  // identically-valued kMinFaderRampSeconds/kMaxFaderRampSeconds - this is
  // a model-layer class (src/model/), which src/launchpad/ already
  // depends on, not the other way around; the same "each file keeps its
  // own small constant" convention this class's own dB helpers already
  // follow. A live press's own duration (LaunchpadManager::
  // faderGlideDurationSeconds()) and a recorded one (getGlideDurationSeconds()
  // above) have to agree on this range for the two to read as the same
  // real-time scale.
  static constexpr float kMinGlideSeconds = 0.03f;
  static constexpr float kMaxGlideSeconds = 8.0f;

  char values_[4] = { '-', '-', '-', '-' };
};

static inline const std::string to_string(const Command & command) {
  auto values = command.data();
  std::string s;
  s += values[0];
  s += values[1];
  s += values[2];
  s += values[3];
  return s;
}

#endif
