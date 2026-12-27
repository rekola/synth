#ifndef _RACKLAYOUT_H_
#define _RACKLAYOUT_H_

#include <optional>
#include <vector>

struct RackSize {
  int rows = 0, cols = 0;
};

// A node of the processing tree as the rack draws it: what it processes stands above it.
struct RackNode {
  int id = 0;
  std::vector<RackNode> upstream; // the branches shown
  bool joins = false;             // its first unit is the bar its branches come together in, any shown or not
  std::vector<RackSize> units;    // from the top down
};

// Where the units of the rack stand, in cells of the whole tree. It knows
// nothing of the view: what depends on that is stand().
class RackLayout {
 public:
  struct Unit {
    int node, index; // which one of the node's
    int segment;
    int row;
    RackSize size;
  };
  // Units with one input, one below another: from a leaf or a join to the next join.
  struct Segment {
    int left = 0, cols = 0; // the widest of its units
    int end = 0;            // of the subtree it is under, which it can be moved along
    int top = 0, bottom = 0;
  };
  struct Join {
    int node;
    int segment; // it begins
    int row;
    std::vector<int> inputs; // segments
  };

  static constexpr int kBetween = 2;      // branches
  static constexpr int kBetweenRoots = 5; // with a rule in the middle

  RackLayout() = default;
  explicit RackLayout(const std::vector<RackNode> & roots);

  int rows() const { return rows_; }
  int cols() const { return cols_; }
  const std::vector<Unit> & units() const { return units_; }
  const std::vector<Segment> & segments() const { return segments_; }
  const std::vector<Join> & joins() const { return joins_; }
  const std::vector<int> & rules() const { return rules_; } // columns
  // The join a segment goes into, null for none.
  const Join * joinAfter(int segment) const;

  // The column a segment is shown at. It stays in view as far as its subtree reaches; one wider than the view stays
  // where it was as long as the view is within it.
  static int stand(const Segment & segment, int view_left, int view_cols, std::optional<int> was = {});

 private:
  int put(const RackNode & node, int row, int col, int & segment);

  std::vector<Unit> units_;
  std::vector<Segment> segments_;
  std::vector<Join> joins_;
  std::vector<int> rules_;
  int rows_ = 0, cols_ = 0;
};

#endif
