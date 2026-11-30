#include "SofaHrtf.h"

#ifdef SYNTH_HAVE_LIBMYSOFA

#include "SofaFileResolver.h"

#include <fmt/core.h>
#include <mysofa.h>

bool SofaHrtf::compiledIn() { return true; }

std::shared_ptr<const SofaHrtf> SofaHrtf::open(int sample_rate, bool announce) {
  auto path = findDefaultSofaFile();
  if (path.empty()) return nullptr;

  int filter_length = 0, err = 0;
  auto * easy = mysofa_open(path.c_str(), static_cast<float>(sample_rate), &filter_length, &err);
  if (!easy || err != 0 || filter_length <= 0) {
    if (easy) mysofa_close(easy);
    return nullptr;
  }
  if (announce) fmt::print(stderr, "Using SOFA file {} for binaural decoding\n", path);
  return std::shared_ptr<const SofaHrtf>(new SofaHrtf(easy, std::move(path), sample_rate, filter_length));
}

SofaHrtf::SofaHrtf(MYSOFA_EASY * easy, std::string path, int sample_rate, int filter_length)
  : easy_(easy), path_(std::move(path)), sample_rate_(sample_rate), filter_length_(filter_length) { }

SofaHrtf::~SofaHrtf() {
  if (easy_) mysofa_close(easy_);
}

int SofaHrtf::measurementCount() const {
  return static_cast<int>(easy_->hrtf->M);
}

SofaHrtf::Position SofaHrtf::measurement(int index) const {
  const float * v = easy_->hrtf->SourcePosition.values;
  auto i = static_cast<size_t>(index) * 3;
  return {v[i], v[i + 1], v[i + 2]};
}

void SofaHrtf::filterNearest(float x, float y, float z, float * left, float * right, float & delay_left, float & delay_right) const {
  std::lock_guard<std::mutex> lock(mutex_);
  mysofa_getfilter_float_nointerp(easy_, x, y, z, left, right, &delay_left, &delay_right);
}

void SofaHrtf::filterInterpolated(float x, float y, float z, float * left, float * right, float & delay_left, float & delay_right) const {
  std::lock_guard<std::mutex> lock(mutex_);
  mysofa_getfilter_float(easy_, x, y, z, left, right, &delay_left, &delay_right);
}

#else

// No libmysofa in this build: there is never an HRTF set, so nothing below the null from open() is ever reached.
bool SofaHrtf::compiledIn() { return false; }

std::shared_ptr<const SofaHrtf> SofaHrtf::open(int, bool) { return nullptr; }

SofaHrtf::SofaHrtf(MYSOFA_EASY * easy, std::string path, int sample_rate, int filter_length)
  : easy_(easy), path_(std::move(path)), sample_rate_(sample_rate), filter_length_(filter_length) { }

SofaHrtf::~SofaHrtf() { }

int SofaHrtf::measurementCount() const { return 0; }
SofaHrtf::Position SofaHrtf::measurement(int) const { return {0, 0, 0}; }
void SofaHrtf::filterNearest(float, float, float, float *, float *, float &, float &) const { }
void SofaHrtf::filterInterpolated(float, float, float, float *, float *, float &, float &) const { }

#endif
