#ifndef _CHOICEMATCH_H_
#define _CHOICEMATCH_H_

#include <cellui/PlainText.h>

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

// Which of a fixed list of choices a typed name means: the label itself (case ignored) wins, else a unique prefix
// of one, accents folded (cellui::toAscii(): "nis tuhrim" is "N\xc4\xab\xc5\xa1 tu\xe1\xb8\xabrim"). The label is the only identifier,
// since a label may itself be a number (a cursor size, "12-EDO").
struct ChoiceMatch {
  // The index when exactly one choice matches, else -1.
  int index = -1;
  // Every choice that matches, when there are several.
  std::vector<int> candidates;
};

inline ChoiceMatch matchChoice(const std::vector<std::string> & labels, std::string_view typed) {
  auto lower = [](std::string_view text) {
    std::string result = cellui::toAscii(text);
    for (auto & c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
  };
  while (!typed.empty() && std::isspace(static_cast<unsigned char>(typed.front()))) typed.remove_prefix(1);
  while (!typed.empty() && std::isspace(static_cast<unsigned char>(typed.back()))) typed.remove_suffix(1);
  auto wanted = lower(typed);
  std::vector<int> exact, prefix;
  for (size_t i = 0; i < labels.size(); i++) {
    auto label = lower(labels[i]);
    if (label == wanted) exact.push_back(static_cast<int>(i));
    else if (label.compare(0, wanted.size(), wanted) == 0) prefix.push_back(static_cast<int>(i));
  }
  ChoiceMatch match;
  auto & found = exact.empty() ? prefix : exact;
  if (found.size() == 1) match.index = found.front();
  else match.candidates = found;
  return match;
}

#endif
