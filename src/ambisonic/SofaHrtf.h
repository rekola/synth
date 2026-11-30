#ifndef _SOFAHRTF_H_
#define _SOFAHRTF_H_

#include <memory>
#include <mutex>
#include <string>

struct MYSOFA_EASY;

// The measured HRTF set of a SOFA file, read once (libmysofa, resampled to the
// output rate) and shared by every binaural decoder, so the file is opened,
// and announced, one time, on the main thread, and not by each thread that
// makes a decoder. This is the one place that knows whether libmysofa is built
// in: without it open() finds nothing, and everything else (the decoders, the
// factory, the Controller) simply sees no HRTF set.
//
// The data is read-only after opening. libmysofa's interpolated lookup keeps
// a scratch buffer in its handle, so lookups are serialised by a mutex; they
// happen only while a decoder is being made, never per audio block.
class SofaHrtf {
 public:
  // Whether libmysofa is built in (SYNTH_ENABLE_BINAURAL). Without it open() always returns null, which is not a
  // missing file: nothing is wrong, binaural decoding is just not part of this build.
  static bool compiledIn();

  // The default SOFA file (findDefaultSofaFile()) at `sample_rate`; null when
  // there is none or it cannot be read. With `announce` it says on stderr which
  // file is used: do that once, before the interface is up.
  static std::shared_ptr<const SofaHrtf> open(int sample_rate, bool announce = false);

  ~SofaHrtf();
  SofaHrtf(const SofaHrtf &) = delete;
  SofaHrtf & operator=(const SofaHrtf &) = delete;

  const std::string & path() const { return path_; }
  int sampleRate() const { return sample_rate_; }
  // The length of every impulse response, in samples at sampleRate().
  int filterLength() const { return filter_length_; }

  // The dataset's own measurement directions (Cartesian, SOFA's convention).
  struct Position {
    float x, y, z;
  };
  int measurementCount() const;
  Position measurement(int index) const;

  // The impulse responses (filterLength() samples each) and delays, in samples, for a direction: the nearest
  // measurement as it is, or interpolated between its neighbours.
  void filterNearest(float x, float y, float z, float * left, float * right, float & delay_left, float & delay_right) const;
  void filterInterpolated(float x, float y, float z, float * left, float * right, float & delay_left, float & delay_right) const;

 private:
  SofaHrtf(MYSOFA_EASY * easy, std::string path, int sample_rate, int filter_length);

  MYSOFA_EASY * easy_;
  std::string path_;
  int sample_rate_;
  int filter_length_;
  mutable std::mutex mutex_;
};

#endif
