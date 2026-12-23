#include "PatternEditor.h"

#include "../Controller.h"
#include "../model/SongStructure.h"
#include "TrackNameEdit.h"

#include <cellui/Semantics.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <variant>

namespace {
constexpr const char * kRowPart = "row";
std::string trackPartId(int track_id) { return "t" + std::to_string(track_id); }
}  // namespace

cellui::SemanticInfo PatternEditor::semantics() const {
  auto info = semanticInfo(cellui::Role::Table);
  if (info.name.empty()) info.name = "Pattern editor";
  return info;
}

std::vector<cellui::SemanticPart> PatternEditor::semanticParts() const {
  std::vector<cellui::SemanticPart> parts;
  const auto & song = getController().getSong();
  const auto track_ids = trackIds(song);
  SongStructure structure(song);
  for (size_t i = 0; i < track_ids.size(); i++) {
    const auto * track = song.getMasterTrack().getChildByInternalId(track_ids[i]);
    if (!track) continue;
    cellui::SemanticPart header;
    header.id = trackPartId(track_ids[i]);
    header.role = cellui::Role::ColumnHeader;
    // What the heading says: "T<N>" and the name, if it has one.
    header.name = track_name_edit::label(structure.getBaselineInfo(track_ids[i]).color_ordinal_, track->getName(), false);
    header.state.selected = static_cast<int>(i) == new_cursor.track;
    header.actions = {cellui::Action::Select};
    parts.push_back(std::move(header));
  }
  cellui::SemanticPart row;
  row.id = kRowPart;
  row.role = cellui::Role::SpinButton;
  row.name = "Row";
  const auto at = source_->cursor();
  const int length = std::max(1, source_->blockLength(at.block));
  row.value = cellui::RangeValue{static_cast<double>(at.row), 0.0, static_cast<double>(length - 1), 1.0};
  if (!source_->cursorLocked()) row.actions = {cellui::Action::SetValue};
  parts.push_back(std::move(row));
  return parts;
}

cellui::ActionResult PatternEditor::performPart(const std::string & id, const cellui::ActionRequest & request) {
  if (!semanticActionAvailable()) return cellui::ActionResult::Unavailable;
  if (id == kRowPart) {
    if (request.action != cellui::Action::SetValue) return cellui::ActionResult::Unsupported;
    if (source_->cursorLocked()) return cellui::ActionResult::Unavailable;
    double wanted = 0;
    if (const auto * i = std::get_if<int64_t>(&request.argument)) wanted = static_cast<double>(*i);
    else if (const auto * d = std::get_if<double>(&request.argument)) wanted = *d;
    else return cellui::ActionResult::InvalidArgument;
    const auto at = source_->cursor();
    const int length = std::max(1, source_->blockLength(at.block));
    if (wanted < 0 || wanted > length - 1) return cellui::ActionResult::InvalidArgument;
    source_->moveCursor(static_cast<int>(wanted) - at.row);
    new_cursor.row = source_->cursor().row;
    return cellui::ActionResult::Applied;
  }
  const auto track_ids = trackIds(getController().getSong());
  for (size_t i = 0; i < track_ids.size(); i++) {
    if (id != trackPartId(track_ids[i])) continue;
    if (request.action != cellui::Action::Select) return cellui::ActionResult::Unsupported;
    setCursorTrack(static_cast<int>(i));
    return cellui::ActionResult::Applied;
  }
  return cellui::ActionResult::Unavailable;
}
