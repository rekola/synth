#ifndef _DEFAULTSONG_H_
#define _DEFAULTSONG_H_

class InstrumentProvider;
class Song;

// What a new song holds: a percussion track and a group of a bass and a piano, a chord stack, in the otonal scale.
void fillDefaultSong(Song & song, const InstrumentProvider & provider);

#endif
