#include "SongSource.h"

#include "../state/ParameterSource.h"

#include <array>
#include <cctype>
#include <cstdlib>
#include <vector>

namespace {

constexpr std::array<const char *, 5> kShapeNames = {"sine", "triangle", "sawUp", "sawDown", "square"};

const std::vector<ParameterDescriptor> & lfoParameters() {
  using P = ParameterDescriptor;
  static const std::vector<P> parameters = {
      {"shape", "Shape", P::Kind::CHOICE, P::Unit::NONE, 0.0f, 1.0f, P::Taper::LINEAR, {{"sine", "Sine"}, {"triangle", "Triangle"}, {"sawUp", "Saw up"}, {"sawDown", "Saw down"}, {"square", "Square"}}},
      {"rows", "Rows", P::Kind::VALUE, P::Unit::ROWS, 0.0625f, 256.0f, P::Taper::LOG},
      {"phase", "Phase", P::Kind::VALUE, P::Unit::DEGREES, 0.0f, 360.0f}};
  return parameters;
}

void load(dsp::LfoSettings & lfo, const ParameterSource & input) {
  const dsp::LfoSettings fresh;
  const auto shape = input.get<std::string>("shape");
  lfo.shape = fresh.shape;
  for (size_t i = 0; i < kShapeNames.size(); i++)
    if (shape == kShapeNames[i]) lfo.shape = static_cast<dsp::LfoSettings::Shape>(i);
  lfo.rows = input.get<float>("rows", fresh.rows);
  lfo.phase = input.get<float>("phase", fresh.phase);
  // A song file is edited by hand: what is no number is the default.
  if (!(lfo.rows > 0.0f) || !(lfo.rows < 1e6f)) lfo.rows = fresh.rows;
  if (!(lfo.phase >= -360.0f && lfo.phase <= 360.0f)) lfo.phase = fresh.phase;
}

void store(const dsp::LfoSettings & lfo, ParameterSource & output) {
  output.set("shape", std::string(kShapeNames[static_cast<size_t>(lfo.shape)]));
  output.set("rows", lfo.rows);
  output.set("phase", lfo.phase);
}

} // namespace

float sourceValue(const SourceSettings & settings, double rows, double rows_per_second) {
  return dsp::lfoValue(std::get<dsp::LfoSettings>(settings), rows, rows_per_second);
}

const char * SongSource::element() const { return "lfo"; }

std::string SongSource::name() const { return sourceName(id()); }

void SongSource::loadParameters(const ParameterSource & input) {
  const auto id = input.get<std::string>("id");
  const std::string_view prefix = element();
  if (id.size() > prefix.size() && id.size() <= prefix.size() + 6 && std::string_view(id).substr(0, prefix.size()) == prefix) {
    const int given = std::atoi(id.c_str() + prefix.size());
    if (given > 0) number = given;
  }
  std::visit([&](auto & kind) { load(kind, input); }, settings);
}

void SongSource::storeParameters(ParameterSource & output) const {
  output.set("id", id());
  std::visit([&](const auto & kind) { store(kind, output); }, settings);
}

std::optional<SongSource> makeSource(std::string_view element) {
  if (element == "lfo") return SongSource{1, dsp::LfoSettings{}};
  return std::nullopt;
}

std::span<const ParameterDescriptor> sourceParameters(std::string_view element) {
  if (element == "lfo") return lfoParameters();
  return {};
}

std::string sourceName(std::string_view id) {
  if (id == kAftertouchSource) return "Aftertouch";
  size_t digits = id.size();
  while (digits > 0 && std::isdigit(static_cast<unsigned char>(id[digits - 1]))) digits--;
  if (digits < id.size() && id.substr(0, digits) == "lfo") return "LFO " + std::string(id.substr(digits));
  return std::string(id);
}
