#ifndef _BUFFERDIRECTORY_H_
#define _BUFFERDIRECTORY_H_

#include "../model/Song.h"

#include <map>
#include <memory>
#include <string>

// What the audio thread knows of the open buffers: an immutable copy of the
// name -> song table and the active name, replaced whole by the UI thread
// whenever a buffer is added, renamed, switched to or killed.
struct BufferDirectory {
  std::string active;
  std::map<std::string, std::shared_ptr<Song> > songs;
  Song * find(const std::string & name) const {
    auto it = songs.find(name);
    return it == songs.end() ? nullptr : it->second.get();
  }
};

#endif
