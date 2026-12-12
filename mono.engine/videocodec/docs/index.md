# Video codec

Reads MPEG-1 program streams (`.mpg`, `.mpeg`).

`VideoClip::Open` checks a file and indexes its pictures. `VideoDecoder` makes
one picture current at a time and converts it to RGBA8:

```cpp
std::string failure;
const auto clip = engine::video::VideoClip::Open(bytes, failure);
engine::video::VideoDecoder decoder(clip);
while (decoder.Decode(clip->FrameAt(seconds), 4) == engine::video::DecodeStatus::Partial) {}
decoder.CopyRgba(pixels);
```

The audio track comes out as an MPEG audio stream for
`engine::audio::DecodeMp3`.

To make a file this engine plays:

```sh
ffmpeg -i in.mp4 -c:v mpeg1video -q:v 4 -bf 2 -c:a mp2 -f mpeg out.mpg
```

Limits: 2048 pixels a side, 1920x1088 pixels in all, 256 MB a file, one video
stream and the first audio stream.
