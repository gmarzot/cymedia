# Changelog

## Unreleased

- `RawSource` reads the bytes of anything the linked libavformat opens, such as an SRT caller or
  listener, unparsed, on a native thread into a bounded buffer: `read1(n)` waits for data and
  returns `b""` at the end; `close()` interrupts the open and a blocked read; `ended`, `error`,
  `options` and an open `timeout` as on `Source`.

## 0.1.4

- In realtime mode a branch no longer abandons its first group: the decode thread waits for it
  through that group, and `input_max_ms` counts from when every branch has left it. NVENC's first
  frames after opening took 150–430 ms and filled the four-frame queue, so most rungs lost their
  first group at every start.

## 0.1.3

- `scripts/build-ffmpeg.sh` builds OpenSSL 3.5 and libsrt 1.5 into FFmpeg, so `Source` opens SRT,
  `rtmps://` and `https://` HLS inputs. `--gpl` builds are now GPLv3: FFmpeg takes OpenSSL 3 only
  under version 3.
- The `nvenc` profile gives H.264 rungs a two-frame rate buffer instead of one. h264_nvenc could not
  hold one frame and ran 6–19% over the rung's bit rate on 1080p60 content; with two it runs 3–6%
  under, after the filler it pads with is stripped. AV1 rungs keep one frame: they hold it.

## 0.1.2

- `Source` reads files and live SRT, RTMP, RTSP, HLS and UDP inputs with libavformat on a native
  thread, and feeds a graph with no Python per frame. Video groups start at key frames; H.264
  comes out length-prefixed with an avcC. `ladder(source=)` configures the decoder from it, and
  `have_protocol()` and `have_format()` report what the linked FFmpeg reads. cymedia now links
  libavformat.

## 0.1.1

- In realtime mode, a packet that has waited `input_max_ms` to be decoded (default 500, 0 to turn
  off) is dropped with the rest of its group, once every encoder has opened. Overload had added
  up to the 240-frame input queue's worth of delay.

## 0.1.0

- `push()` drops a frame of a group older than one already pushed, with an input-dropped
  event, instead of decoding it: a late group tail stalled the decoder until the next keyframe.
- Python 3.14: tested in CI and in the release smoke test.
- `bench/compare_paths.py`: the same NVENC ladder through cymedia, the FFmpeg CLI and PyAV.

## 0.1.0a3

- `videotoolbox` ladder profile: H.264 on Apple's VideoToolbox.
- `scripts/build-ffmpeg.sh` builds a pinned FFmpeg with what the profiles need, on Linux and macOS.
- Hardware profiles work on FFmpeg 9, which needs the hardware frames context before the filter
  source initializes.
- A build links the FFmpeg `pkg-config` names, even when Python's library directory holds another.

## 0.1.0a2

- AV1 ladders: `ladder(..., codec="av1")` encodes with `av1_nvenc`, or libaom in realtime mode
  on the `cpu` profile, a keyframe at each group start; padding OBUs are stripped like H.264
  filler. `CODECS` lists the codecs, and `PROFILES` makers take the codec.
- An encoder that fails to open is retried only when the frame size or format changes, not on
  every frame.

## 0.1.0a1

First alpha.

- Graph engine: decode once, a filter chain and an encoder per branch, source group and object
  numbers carried to every output, a keyframe at each group start.
- Realtime drop policy at group granularity, with input and branch events; frames wait while a
  branch's encoder first opens.
- C sink ABI, a queue sink for Python, and native sinks passed as capsules.
- ABR ladder profiles for NVENC and software, and a live delay bench.
