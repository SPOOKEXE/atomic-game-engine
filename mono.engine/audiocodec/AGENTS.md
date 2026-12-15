# audiocodec - module invariants

L8, `shared` tier. Sample buffers and bounded audio decoding. The headers keep the
`engine/audio/` path and the `engine::audio` namespace.

## Bytes in, owned samples out

Depends on `core` and the private minimp3 decoder. It opens no file, owns no device,
reads no world, starts no thread and never depends on the mixer.

## Decoders refuse hostile bytes

- Check every length in the file against the bytes that arrived, before reading or
  allocating. Do not trust the RIFF size field.
- A WAV chunk past the end is refused, not clamped. A clamp hides the corruption.
- An MP3's input size bounds nothing. Check `MAXIMUM_MP3_SAMPLES` before each append.
- Skip an ID3v2 tag by its length and never scan through it. Cover art contains
  false frame syncs.
- An MP3 that changes rate or channel count part way is refused.
- A truncated MP3 keeps its complete frames, since each decodes alone.
- An unknown format is refused, never guessed. A wrong guess is noise at full volume.
  A new codec is a licence decision first.

The MP3 fixture is pinned against ffmpeg's decode of the same bytes. Keep it that
way: a decoder checked only against itself is not checked.

No vendor type appears in a header.
