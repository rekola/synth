#include "TestFramework.h"

#include "../src/ui/RackLayout.h"

#include <algorithm>

namespace {

RackNode leaf(int id, int rows = 10, int cols = 20) { return {id, {}, false, {{rows, cols}}}; }
// A node of several branches: its bar, then a device.
RackNode shared(int id, std::vector<RackNode> upstream, int rows = 5, int cols = 30) { return {id, std::move(upstream), true, {{1, 12}, {rows, cols}}}; }

const RackLayout::Unit & unit(const RackLayout & layout, int node, int index = 0) {
  static const RackLayout::Unit none{-1, -1, 0, -1, {}};
  for (auto & unit : layout.units())
    if (unit.node == node && unit.index == index) return unit;
  CHECK(false);
  return none;
}
const RackLayout::Segment & segmentOf(const RackLayout & layout, int node, int index = 0) { return layout.segments()[static_cast<size_t>(unit(layout, node, index).segment)]; }
int count(const RackLayout & layout, int node, int index) {
  return static_cast<int>(std::count_if(layout.units().begin(), layout.units().end(), [&](auto & unit) { return unit.node == node && unit.index == index; }));
}

} // namespace

TEST(rack_layout_of_a_chain_is_one_segment) {
  const RackLayout layout({{3, {{2, {leaf(1)}, false, {{5, 40}}}}, false, {{1, 8}}}});
  CHECK(layout.segments().size() == 1 && layout.joins().empty());
  CHECK(unit(layout, 1).row == 0 && unit(layout, 2).row == 10 && unit(layout, 3).row == 15);
  CHECK(layout.rows() == 16 && layout.cols() == 40);
}

TEST(rack_layout_puts_branches_side_by_side_and_the_shared_device_under_the_longest) {
  const RackLayout layout({shared(9, {leaf(1, 4), leaf(2, 12), leaf(3, 7)})});
  CHECK(unit(layout, 1).row == 0 && unit(layout, 2).row == 0 && unit(layout, 3).row == 0);
  CHECK(segmentOf(layout, 1).left == 0);
  CHECK(segmentOf(layout, 2).left == 20 + RackLayout::kBetween);
  CHECK(segmentOf(layout, 3).left == 2 * (20 + RackLayout::kBetween));
  CHECK(unit(layout, 9, 0).row == 12 && unit(layout, 9, 1).row == 13);
  CHECK(count(layout, 9, 1) == 1);
  // The size of a device is its own, whatever is over it.
  CHECK(unit(layout, 9, 1).size.cols == 30);
  CHECK(layout.joins().size() == 1);
  auto & join = layout.joins().front();
  CHECK(join.inputs.size() == 3 && join.segment == unit(layout, 9).segment);
  for (int id : {1, 2, 3}) CHECK(layout.joinAfter(unit(layout, id).segment) == &join);
  // The wire of a shorter branch has the rows in between.
  CHECK(segmentOf(layout, 1).bottom == 4 && join.row == 12);
}

TEST(rack_layout_nests_shared_devices) {
  RackNode at = leaf(0);
  constexpr int kDepth = 60;
  for (int i = 1; i <= kDepth; i++) at = shared(i, {std::move(at), leaf(1000 + i)});
  const RackLayout layout({at});
  CHECK(static_cast<int>(layout.joins().size()) == kDepth);
  for (int i = 1; i <= kDepth; i++) {
    CHECK(count(layout, i, 1) == 1);
    if (i > 1) CHECK(unit(layout, i).row == unit(layout, i - 1, 1).row + 5);
    // Each is within its own subtree only.
    CHECK(segmentOf(layout, i).end == segmentOf(layout, 1000 + i).end);
  }
}

TEST(rack_layout_goes_on_under_a_shared_device_with_the_next_one) {
  const RackLayout layout({{5, {shared(4, {leaf(1), leaf(2)})}, false, {{3, 50}}}});
  CHECK(unit(layout, 5).segment == unit(layout, 4, 1).segment);
  CHECK(unit(layout, 5).row == unit(layout, 4, 1).row + 5);
  // It is wider than all over it, so there is nothing to move along.
  CHECK(layout.cols() == 50 && segmentOf(layout, 5).end == 50);
}

// A folded device and a hidden branch are other sizes and fewer branches to it.
TEST(rack_layout_of_folded_devices_and_hidden_branches) {
  const RackLayout folded({shared(9, {leaf(1, 1, 8), leaf(2)})});
  CHECK(segmentOf(folded, 2).left == 8 + RackLayout::kBetween);
  CHECK(unit(folded, 9).row == 10);
  const RackLayout one({shared(9, {leaf(1, 1, 8)})});
  CHECK(one.joins().size() == 1 && one.joins().front().inputs.size() == 1);
  CHECK(unit(one, 9).row == 1);
  const RackLayout none({shared(9, {})});
  CHECK(none.joins().size() == 1 && none.joins().front().inputs.empty());
  CHECK(unit(none, 9).row == 0 && none.cols() == 30);
}

TEST(rack_layout_keeps_roots_apart) {
  const RackLayout layout({leaf(1), leaf(2, 30, 9)});
  CHECK(layout.rules().size() == 1 && layout.rules()[0] >= 20 && layout.rules()[0] < segmentOf(layout, 2).left);
  CHECK(layout.rows() == 30 && layout.cols() == 29 + RackLayout::kBetweenRoots);
  CHECK(RackLayout(std::vector<RackNode>{}).cols() == 0);
}

TEST(rack_layout_shared_device_stays_in_view_within_its_subtree) {
  const RackLayout layout({shared(9, {leaf(1, 10, 100), leaf(2, 10, 100)})});
  auto & segment = segmentOf(layout, 9);
  auto at = [&](int left, int view = 80) { return RackLayout::stand(segment, left, view); };
  CHECK(at(0) == 0);
  CHECK(at(50) == 50);
  CHECK(at(172) == 172);
  CHECK(at(190) == 172); // its right end is that of the subtree
  // A branch has nowhere to go.
  CHECK(RackLayout::stand(segmentOf(layout, 1), 50, 80) == 0);
}

// Every column of a device wider than the view can be scrolled to, from both sides, wherever it stands.
TEST(rack_layout_device_wider_than_the_view_can_be_seen_whole) {
  const RackLayout layout({shared(9, {leaf(1, 10, 100), leaf(2, 10, 100)}, 5, 60)});
  auto & segment = segmentOf(layout, 9);
  constexpr int kView = 24;
  int at = segment.left, first = 60, last = 0;
  auto scroll = [&](int left) {
    at = RackLayout::stand(segment, left, kView, at);
    CHECK(at >= segment.left && at + segment.cols <= segment.end);
    first = std::min(first, left - at);
    last = std::max(last, left + kView - at);
  };
  for (int left = 0; left <= 100; left++) scroll(left);
  CHECK(first == 0 && last == 60);
  CHECK(at == 100 + kView - 60);
  // On the way back it stands still until its left end is reached.
  const int stood = at;
  for (int left = 99; left >= stood; left--) {
    scroll(left);
    CHECK(at == stood);
  }
  scroll(stood - 5);
  CHECK(at == stood - 5);
}
