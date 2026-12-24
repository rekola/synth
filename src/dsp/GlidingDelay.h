#ifndef _GLIDINGDELAY_H_
#define _GLIDINGDELAY_H_

namespace dsp {

// The length of a delay line's read, changed without a click: a new length is
// crossfaded in from the old one. One asked for during a crossfade waits for
// its end, so a knob being turned gives a row of short crossfades.
class GlidingDelay {
 public:
  void snapTo(int length) {
    length_ = previous_ = wanted_ = length;
    remaining_ = 0;
  }
  void glideTo(int length, int frames) {
    wanted_ = length;
    fade_frames_ = frames > 0 ? frames : 1;
    if (remaining_ == 0 && wanted_ != length_) begin();
  }

  int length() const { return wanted_; }
  bool isGliding() const { return remaining_ > 0; }

  // The sample `length` before `write_pos` in the ring buffer; called once a sample.
  float read(const float * buffer, int size, int write_pos) {
    const float now = at(buffer, size, write_pos, length_);
    if (remaining_ == 0) return now;
    const float old = at(buffer, size, write_pos, previous_);
    const float left = static_cast<float>(remaining_) / static_cast<float>(fade_total_);
    if (--remaining_ == 0 && wanted_ != length_) begin();
    return now + (old - now) * left * left * (3.0f - 2.0f * left);
  }

 private:
  static float at(const float * buffer, int size, int write_pos, int length) {
    int pos = write_pos - length;
    if (pos < 0) pos += size;
    return buffer[pos];
  }
  void begin() {
    previous_ = length_;
    length_ = wanted_;
    remaining_ = fade_total_ = fade_frames_;
  }

  int length_ = 1, previous_ = 1, wanted_ = 1;
  int remaining_ = 0, fade_total_ = 1, fade_frames_ = 1;
};

} // namespace dsp

#endif
