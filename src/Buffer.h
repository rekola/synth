#ifndef _BUFFER_H_
#define _BUFFER_H_

#include "model/Song.h"
#include "util/MessageLog.h"

#include <memory>
#include <string>
#include <utility>

// Something the person can switch to, as in Emacs: a song, or the history of
// the status line's messages. The Controller keeps them by name; the UI shows
// the workspace the active one's kind calls for.
class Buffer {
 public:
  enum class Kind { SONG, MESSAGES };

  explicit Buffer(std::string name) : name_(std::move(name)) {}
  virtual ~Buffer() = default;

  const std::string & name() const { return name_; }
  void rename(std::string name) { name_ = std::move(name); }
  virtual Kind kind() const = 0;
  // Whether killing it removes it. A buffer that is not closable is only put away.
  virtual bool closable() const = 0;

 private:
  std::string name_;
};

// A song: the one kind the audio thread plays.
class SongBuffer : public Buffer {
 public:
  SongBuffer(std::string name, std::shared_ptr<Song> song) : Buffer(std::move(name)), song_(std::move(song)) {}
  Kind kind() const override { return Kind::SONG; }
  bool closable() const override { return true; }
  const std::shared_ptr<Song> & song() const { return song_; }

 private:
  std::shared_ptr<Song> song_;
};

// The history of the messages the status line has shown. Not a song: it plays
// nothing and has nothing to save.
class MessagesBuffer : public Buffer {
 public:
  static constexpr const char * kName = "*Messages*";
  MessagesBuffer() : Buffer(kName) {}
  Kind kind() const override { return Kind::MESSAGES; }
  bool closable() const override { return false; }
  MessageLog & log() { return log_; }
  const MessageLog & log() const { return log_; }

 private:
  MessageLog log_;
};

#endif
