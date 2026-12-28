#include "SongSettings.h"

#include <algorithm>
#include <charconv>
#include <fmt/format.h>

#include "../model/Note.h"
#include "../model/PatternBlockOps.h"
#include "../model/Song.h"
#include "../model/TimeSignature.h"

namespace songsettings {

namespace {

constexpr int kMinTempo = 20, kMaxTempo = 300; // Controller::setTempo()

std::string trimmed(const std::string & s) {
  auto first = s.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  return s.substr(first, s.find_last_not_of(' ') - first + 1);
}

std::optional<int> wholeNumber(const std::string & text) {
  auto s = trimmed(text);
  int value = 0;
  auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
  if (s.empty() || error != std::errc() || end != s.data() + s.size()) return std::nullopt;
  return value;
}

std::optional<Tuning> tuningNamed(const std::string & label) {
  for (auto tuning : kPitchedTunings)
    if (tuningLabel(tuning) == label) return tuning;
  return std::nullopt;
}

std::optional<Scale> scaleNamed(const std::string & label) {
  for (auto scale : kAllScales)
    if (scaleLabel(scale) == label) return scale;
  return std::nullopt;
}

// A pitch class name of the tuning as typed: "c#" and "Bb" read as C♯ and B♭. The song's own spelling, or none.
std::optional<std::string> keyName(Tuning tuning, const std::string & typed) {
  auto text = trimmed(typed);
  if (text.empty()) return std::nullopt;
  std::string spelled;
  for (size_t i = 0; i < text.size(); i++) {
    if (i == 0) spelled += static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    else if (text[i] == '#') spelled += "♯";
    else if (text[i] == 'b' && i == 1 && text.size() > 1) spelled += "♭";
    else spelled += text[i];
  }
  for (int i = 0; i < edoStepsFor(tuning); i++)
    if (Note::keyToString(tuning, i) == spelled) return spelled;
  return std::nullopt;
}

} // namespace

std::vector<std::string> keyNames(Tuning tuning) {
  std::vector<std::string> names;
  for (int i = 0; i < edoStepsFor(tuning); i++) names.push_back(Note::keyToString(tuning, i));
  return names;
}

std::vector<std::string> keyNamesFor(const std::vector<std::string> & values) {
  if (values.size() != kFieldCount) return {};
  auto tuning = tuningNamed(values[TUNING]);
  return tuning ? keyNames(*tuning) : std::vector<std::string>();
}

std::string tuningLabel(Tuning tuning) { return fmt::format("{}-EDO", edoStepsFor(tuning)); }

std::vector<FieldSpec> fieldsFor(const Song & song) {
  std::vector<FieldSpec> fields(kFieldCount);
  fields[KEY] = {"Key", Note::keyToString(song.getTuning(), song.getKey()), keyNames(song.getTuning()), "", true};
  fields[SCALE] = {"Scale", scaleLabel(song.getScale()), {}, ""};
  for (auto scale : kAllScales) fields[SCALE].options.push_back(scaleLabel(scale));
  fields[TUNING] = {"Tuning system", tuningLabel(song.getTuning()), {}, ""};
  for (auto tuning : kPitchedTunings) fields[TUNING].options.push_back(tuningLabel(tuning));
  fields[TIME_SIGNATURE] = {"Time signature", song.getTimeSignature().toString(), {}, "n/d, such as 4/4 or 6/8"};
  fields[LAUNCH_QUANTIZATION] = {"Launch quantization", std::to_string(song.getLaunchQuantization()), {}, "rows, 0 = the next bar"};
  fields[TEMPO] = {"Tempo", std::to_string(song.getTempo()), {}, "beats per minute"};
  fields[LIMITER] = {"Limiter", song.getLimiter() ? "1" : "0", {}, "", false, true};
  return fields;
}

std::string check(const std::vector<std::string> & values) {
  if (values.size() != kFieldCount) return "Missing fields";
  auto tuning = tuningNamed(values[TUNING]);
  auto scale = scaleNamed(values[SCALE]);
  if (!tuning || !scale) return "Unknown scale or tuning";
  if (!trimmed(values[KEY]).empty() && !keyName(*tuning, values[KEY])) return fmt::format("Key: {} has no note \"{}\"", values[TUNING], trimmed(values[KEY]));
  if (!scaleSupportsTuning(*scale, *tuning)) return fmt::format("The {} scale is out of tune in {}", scaleLabel(*scale), values[TUNING]);
  auto signature = TimeSignature::parse(values[TIME_SIGNATURE]);
  if (!signature || !signature->isSet()) return "Time signature: not one a row grid can hold (n/d)";
  auto quantization = wholeNumber(values[LAUNCH_QUANTIZATION]);
  if (!quantization || *quantization < 0 || *quantization > Song::kMaxLaunchQuantization) return fmt::format("Launch quantization: a number of rows, 0-{}", Song::kMaxLaunchQuantization);
  auto tempo = wholeNumber(values[TEMPO]);
  if (!tempo || *tempo < kMinTempo || *tempo > kMaxTempo) return fmt::format("Tempo: {}-{} beats per minute", kMinTempo, kMaxTempo);
  return {};
}

std::string summary(const std::vector<std::string> & values) {
  if (values.size() != kFieldCount) return {};
  auto quantization = wholeNumber(values[LAUNCH_QUANTIZATION]);
  if (!quantization || *quantization < 0) return {};
  return *quantization == 0 ? "Launches wait for the next bar" : fmt::format("Launches wait for a multiple of {} rows", *quantization);
}

std::string apply(Song & song, const std::vector<std::string> & values) {
  if (!check(values).empty()) return {};
  const auto new_tuning = tuningNamed(values[TUNING]);
  const auto new_scale = scaleNamed(values[SCALE]);
  const auto new_signature = TimeSignature::parse(values[TIME_SIGNATURE]);
  const auto new_quantization = wholeNumber(values[LAUNCH_QUANTIZATION]);
  const auto new_tempo = wholeNumber(values[TEMPO]);
  if (!new_tuning || !new_scale || !new_signature || !new_quantization || !new_tempo) return {}; // check() has refused these
  const auto tuning = *new_tuning;
  const auto scale = *new_scale;
  const auto signature = *new_signature;
  const int quantization = *new_quantization, tempo = *new_tempo;

  const bool limiter = values[LIMITER] == "1";
  std::vector<std::string> done;
  Song::Edit edit(song, "song settings");
  // The tuning first, which moves the notes and the key; then the scale; then the key, spelled in the tuning. Neither of those
  // touches a note.
  if (tuning != song.getTuning()) {
    int converted = convertSongTuning(song, tuning);
    done.push_back(fmt::format("Tuning {}, {} notes converted", tuningLabel(tuning), converted));
  }
  if (scale != song.getScale()) {
    song.setScale(scale);
    done.push_back("Scale " + scaleLabel(scale));
  }
  if (auto key = keyName(tuning, values[KEY])) {
    if (song.getKey() < 0 || Note::keyToString(tuning, song.getKey()) != *key) {
      song.setKey(Note::stringToKey(tuning, *key));
      done.push_back("Key " + *key);
    }
  }
  if (signature != song.getTimeSignature()) {
    song.setTimeSignature(signature);
    done.push_back("Time signature " + signature.toString());
  }
  if (quantization != song.getLaunchQuantization()) {
    song.setLaunchQuantization(quantization);
    done.push_back(quantization == 0 ? std::string("Launch quantization: next bar") : fmt::format("Launch quantization: {} rows", quantization));
  }
  if (tempo != song.getTempo()) {
    song.setTempo(static_cast<short>(tempo));
    done.push_back(fmt::format("Tempo {}", tempo));
  }
  if (limiter != song.getLimiter()) {
    song.setLimiter(limiter);
    done.push_back(limiter ? "Limiter on" : "Limiter off");
  }
  if (done.empty()) return "Song settings unchanged";
  std::string out;
  for (auto & part : done) out += (out.empty() ? "" : "; ") + part;
  return out;
}

} // namespace songsettings
