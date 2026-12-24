#ifndef _RETIRE_H_
#define _RETIRE_H_

#include <cstddef>
#include <functional>
#include <memory>

// Gives an object up without destroying it on the calling thread. The audio thread uses it for what it must not
// wait for or pay for: a track state a worker may still be rendering, a buffer's whole state with its worker
// threads (destroying one joins them).
//
// A background thread destroys the object once `ready()` says nothing uses it any more. Handing over is lock-free
// and never waits; `ready` is called only from the background thread.
namespace retire {

void later(std::shared_ptr<void> object, std::function<bool()> ready = nullptr);

// Does `work` on that thread, soon (it looks for some every 20 ms or oftener).
// For what the audio thread needs but must not make; lock-free, as later() is.
void elsewhere(std::function<void()> work);

template <typename T>
void later(std::unique_ptr<T> object, std::function<bool()> ready = nullptr) {
  later(std::shared_ptr<void>(std::shared_ptr<T>(std::move(object))), std::move(ready));
}

// Objects handed over and not yet destroyed.
size_t pending();
// Waits until all of them are destroyed (the end of a test, a program exit).
void drain();

} // namespace retire

#endif
