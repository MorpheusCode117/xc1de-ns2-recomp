# Films and the media path

How the game's pre-rendered films are played by the recompiled build, and the parts that are easy to get wrong. The
game's movie player lives in guest code and talks to `nn::codec`; the runtime implements `nn::codec` on the host and
lets the guest player drive it exactly as the SDK's own library would. The runtime does not decode through any
shortcut of its own.

Host decoders in the runtime: AV1 through dav1d (or FFmpeg with D3D11VA hardware decoding when the FFmpeg DLLs sit
beside `xc1de_rt.dll`; a GPU without hardware AV1 falls back to the CPU decoder), VP8/VP9 through libvpx, and
Vorbis audio through libvorbis. Which codec a given film uses depends on the film.

## The layers

```
guest player (subsdk0, movie::)          <- state machine, owns the scene
  MediaExtractor (guest)                 <- demuxes the file through nn::fs
  MediaDecoder -> VideoDecoder           <- owns the output buffers and fences
    nn::codec  (host, src/media/video_codec.cpp)
      dav1d / D3D11VA / libvpx           <- the actual decoder
    nn::codec audio (host, src/media/movie_adec.cpp)
      Vorbis
```

## The codec protocol, as the player uses it

- **InitDecoderImagePool**: the guest asks for `w x h`, a format and a count; the pool is the buffer the player reads
  from. Keep the count the guest asked for: a pool that silently holds fewer images stalls the first frame.
- **Acquire**: returns an index and a fence. If the pool has no free buffer the SDK answers `3604` and the client
  polls; returning success there makes the player spin. If a buffer is free but no picture is ready, decode one
  packet inline rather than handing out a fence nothing will complete: a client waiting on such a fence makes no
  further call, so nothing ever completes it (the "green first frame" bug).
- **Submit**: take every packet. The client never looks at the "queue full" result (`3603`) and does not retry.
- **Properties**: `3604` until the buffer holds a picture, then width, height, timestamp and the end-of-stream flag.
- **Release**: returns the buffer to the pool and bumps its generation; fences are generation-tagged.

The end of a stream is **its own output**: every picture goes out unflagged, then one output with no picture
(`w = h = 0`) carries the flag. Players drop an output that carries the flag instead of showing it and then wait for
the picture they counted on, so a flag on a real picture never completes.

## The audio track and the end of a film

The player's finish condition covers every track, so a track that never ends keeps the whole film from finishing.
Whatever the audio path does, it must report an end: a zero-byte packet is that end. A runtime built without
libvorbis never advances the audio track and so never finishes the film; the release link refuses to configure
without it (`NXRT_ALLOW_NO_VORBIS=1` overrides that for a deliberately silent test build).

When a film plays over a live scene, the scene only resumes when the player says it has finished. If any track misses
its end, the picture freezes on the last frame, the scene waits, and eventually gives up and skips ahead.

## Debugging

- `[media] player_trace` and `[media] video_decoder_log` in `nxrt.ini`: the player's messages, timers, fences, the
  decoder's queues, and a thread dump when no picture arrives for a second.
- `<exe>.names` beside the executable (written by the lift) lets thread dumps name guest functions instead of
  printing addresses.
- `xc1de_rt.map` beside the runtime DLL names the host frames of a stalled film; the start-up log's
  `host symbols:` line says whether it was read.
- [COMPATIBILITY.md](COMPATIBILITY.md) lists what still looks wrong.

## Mistakes worth not repeating

1. **Flagging a picture with end of stream.** Players drop it and wait for the picture they counted on.
2. **Waiting for the client to read the end.** A client that stops one picture short never reads it; deliver the flag
   as a separate output.
3. **Treating the film's audio as sound only.** It is also a clock, and it still has to end.
4. **Completing fences only on guest calls.** A client parked in a fence makes no call; complete it at acquire time
   when there is nothing to pair.
5. **Naming frames by the nearest preceding symbol.** Exports are sparse; an address far past a name is not that
   function.
6. **Letting a fix depend on a diagnostic flag.** A default-on setting has to be exercised by a default-off machine:
   test the package, not only the dev profile.
