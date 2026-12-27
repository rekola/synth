#include "RackLayout.h"

#include <algorithm>

RackLayout::RackLayout(const std::vector<RackNode> & roots) {
  for (auto & root : roots) {
    if (&root != &roots.front()) {
      rules_.push_back(cols_ + kBetweenRoots / 2);
      cols_ += kBetweenRoots;
    }
    int segment = -1;
    cols_ += put(root, 0, cols_, segment);
  }
  for (auto & segment : segments_) rows_ = std::max(rows_, segment.bottom);
}

// Returns the columns of the subtree, and the segment it ends in.
int RackLayout::put(const RackNode & node, int row, int col, int & segment) {
  int cols = 0;
  std::vector<int> inputs;
  for (auto & child : node.upstream) {
    if (!inputs.empty()) cols += kBetween;
    cols += put(child, row, col + cols, segment);
    inputs.push_back(segment);
  }
  if (inputs.size() != 1 || node.joins) {
    int top = row;
    for (int input : inputs) top = std::max(top, segments_[static_cast<size_t>(input)].bottom);
    segment = static_cast<int>(segments_.size());
    segments_.push_back({col, 0, col, top, top});
    if (node.joins) joins_.push_back({node.id, segment, top, std::move(inputs)});
  }
  auto & under = segments_[static_cast<size_t>(segment)];
  for (size_t i = 0; i < node.units.size(); i++) {
    units_.push_back({node.id, static_cast<int>(i), segment, under.bottom, node.units[i]});
    under.bottom += node.units[i].rows;
    under.cols = std::max(under.cols, node.units[i].cols);
  }
  cols = std::max(cols, under.cols);
  under.end = col + cols;
  return cols;
}

const RackLayout::Join * RackLayout::joinAfter(int segment) const {
  for (auto & join : joins_)
    if (std::find(join.inputs.begin(), join.inputs.end(), segment) != join.inputs.end()) return &join;
  return nullptr;
}

int RackLayout::stand(const Segment & segment, int view_left, int view_cols, std::optional<int> was) {
  const int last = std::max(segment.left, segment.end - segment.cols);
  int at = view_left;
  if (segment.cols > view_cols) at = std::clamp(was.value_or(segment.left), view_left + view_cols - segment.cols, view_left);
  return std::clamp(at, segment.left, last);
}
