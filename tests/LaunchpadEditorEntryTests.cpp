#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/launchpad/LaunchpadManager.h"
#include "../src/launchpad/LaunchpadPadEvent.h"

#include <vector>

namespace {

struct Call {
  int note;
  int velocity;
  bool press;
  int pad_id;
};

LaunchpadPadEvent pad(LaunchpadPadEvent::Kind kind, int x = 4, int y = 0) {
  return LaunchpadPadEvent(0, x, y, kind, 100, LaunchpadProtocol::Model::MINI_MK3);
}

} // namespace

// A Note-mode pad that records nothing is offered to the pattern editor; its release follows the press.
TEST(launchpad_pad_is_offered_to_the_editor_and_its_release_follows) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  LaunchpadManager manager;
  std::vector<Call> calls;
  bool take = true;
  manager.setEditorNoteInput([&](int note, int velocity, bool press, int pad_id, std::optional<std::size_t>) {
    calls.push_back({note, velocity, press, pad_id});
    return take && press;
  });
  manager.handleRawButton(96, 0, controller); // Note mode: a device is in it by pressing its button
  CHECK(manager.gridMode(0) == LaunchpadManager::GridMode::NOTES);
  manager.handlePadEvent(pad(LaunchpadPadEvent::PRESS), controller, 0, 1);
  CHECK(calls.size() == 1 && calls[0].press && calls[0].velocity == 100 && calls[0].note >= 0);
  manager.handlePadEvent(pad(LaunchpadPadEvent::AFTERTOUCH), controller, 0, 1);
  CHECK(calls.size() == 1); // pressure of a taken pad goes nowhere else
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(calls.size() == 2 && !calls[1].press && calls[1].pad_id == calls[0].pad_id);
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(calls.size() == 2); // once

  // A press the editor leaves is the manager's own, and its release is not the editor's.
  take = false;
  manager.handlePadEvent(pad(LaunchpadPadEvent::PRESS), controller, 0, 1);
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(calls.size() == 3 && calls[2].press);
}
