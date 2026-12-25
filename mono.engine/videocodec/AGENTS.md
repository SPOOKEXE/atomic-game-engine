# videocodec - module invariants

L8, shared. Checks, indexes and decodes video bytes. Nothing else.

## Bytes in, pictures out

This module depends only on core and the private pl_mpeg decoder. Refuse an
edge to anything else: it reads through the `VideoFile` its caller gives it,
opens no file, owns no device, starts no thread and
reads no clock. The client decides when to decode and on which thread.

`VideoClip` holds an index and never the file. The container is walked through
a small window and a decoder reads one coded picture at a time, so a long video
costs its index. A read can fail or return other bytes later. Check lengths
again at each read and end the video, never trust the first walk.

`VideoClip` is immutable and shared. `VideoDecoder` is one reader with its own
position, used by one thread at a time.

## MPEG-1 only, and it says so

A program stream with MPEG-1 video is the one format read. MP4, MPEG-2 and the
rest are refused with a reason. Another format is a vendored decoder and a
licence decision, not an extension added to a table.

## The container is ours, the pictures are the vendor's

pl_mpeg also has a demuxer, a seek and an audio decoder. **Do not call them.**
They subtract header sizes from lengths in the file and step past the end of
their buffer, so hostile bytes read out of bounds. `Clip.cpp` walks the
container with every length checked and builds an index. `Decoder.cpp` is given
picture payloads from that index and no length field from the file.

`Decoder.cpp` also owns the vendor's memory. The guard bytes around each block
and the cleared allocation both hold real faults. Its header comment names them.
Do not replace them with `malloc`.

## Every claim in the file is bounded

File size, picture side, picture area, picture count, coded picture size and
slices per picture each have a limit, checked before memory or time is spent.
A change that reads a new field adds its limit, a refusal test and runs
`just video-fuzz`.

Audio leaves as an MPEG audio stream. `engine::audio::DecodeMp3` decodes layer
II and bounds its output. There is no second audio decoder here.
