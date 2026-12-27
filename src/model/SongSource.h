#ifndef _SOURCE_H_
#define _SOURCE_H_

#include "../dsp/Lfo.h"
#include "ParameterDescriptor.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

class ParameterSource;

// What one kind of source is set to. A kind is a type here with its element
// name, its table of parameters and its value (Source.cpp); what takes a
// source to a parameter does not know which kind it has.
using SourceSettings = std::variant<dsp::LfoSettings>;

// The value in -1..1 at `rows` rows from where the source counts from.
float sourceValue(const SourceSettings & settings, double rows, double rows_per_second);

// The pressure on a held note, 0 to 1 and 0 at rest: a source every song has,
// named by a routing and in no list. Each note has its own.
constexpr std::string_view kAftertouchSource = "aftertouch";

// A source in the song's list.
struct SongSource {
  int number = 1; // among those of its kind
  SourceSettings settings;

  bool operator==(const SongSource &) const = default;

  // The kind: the element's name in a song file.
  const char * element() const;
  std::string id() const { return element() + std::to_string(number); }
  std::string name() const;

  void loadParameters(const ParameterSource & input);
  void storeParameters(ParameterSource & output) const;
};

// A new source of the kind an element names, or none.
std::optional<SongSource> makeSource(std::string_view element);
// The settings of a kind, by the attribute they are stored under; empty for none.
std::span<const ParameterDescriptor> sourceParameters(std::string_view element);
// What `id` ("lfo2") is called, or `id` itself where it is no such thing.
std::string sourceName(std::string_view id);

#endif
