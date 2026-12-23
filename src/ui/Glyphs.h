#ifndef _GLYPHS_H_
#define _GLYPHS_H_

// The symbols the interface draws, so each has one spelling. Note names and
// accidentals are musical data and are not here.
namespace glyph {
  // A clip's or a scene's launch and stop buttons.
  inline constexpr const char * kPlay = "▷";
  inline constexpr const char * kStop = "◻";
  // A clip slot's record states.
  inline constexpr const char * kRecordArmed = "○";
  inline constexpr const char * kRecording = "●";
  // The transport button's two states.
  inline constexpr const char * kTransportPlaying = "▸";
  inline constexpr const char * kTransportStopped = "▪";
  // A track heading's toggle.
  inline constexpr const char * kCollapsed = "▸";
  inline constexpr const char * kExpanded = "◂";

  // The Caps Lock key, where the display reports it.
  inline constexpr const char * kCapsLock = "⇪";

  inline constexpr const char * kLoop = "↻";
  inline constexpr const char * kEdited = "✎";
  inline constexpr const char * kDiamond = "◆";
  inline constexpr const char * kQuarterNote = "♩";

  // The input a track monitors: notes or audio.
  inline constexpr const char * kKeyboard = "🎹";
  inline constexpr const char * kMicrophone = "🎤";
  // How far a loop has got, by quarters.
  inline constexpr const char * kPies[] = {"○", "◔", "◑", "◕"};
  // A cell filled from the left, by eighths.
  inline constexpr const char * kLeftBlocks[] = {" ", "▏", "▎", "▍", "▌", "▋", "▊", "▉", "█"};

  inline constexpr const char * kLeftHalfBlock = "▌";
  inline constexpr const char * kVerticalLine = "│";
  inline constexpr const char * kHorizontalLine = "─";
}

#endif
