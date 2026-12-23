"""Decode real in-memory PCM through the public Python media API."""
import io
import struct
import wave

import iivisualcodec


buffer = io.BytesIO()
with wave.open(buffer, "wb") as output:
    output.setnchannels(1)
    output.setsampwidth(2)
    output.setframerate(8000)
    output.writeframes(struct.pack("<4h", -16384, 0, 8192, 16384))
decoded = iivisualcodec.decode_audio(buffer.getvalue(), 0)
assert decoded["sample_rate"] == 8000
assert decoded["channels"] == 1
assert decoded["codec"] == "pcm_s16le"
samples = b"".join(chunk["samples_f32_native"] for chunk in decoded["chunks"])
values = struct.unpack("=4f", samples)
assert all(abs(actual - expected) < 1e-6 for actual, expected in zip(values, (-0.5, 0.0, 0.25, 0.5)))

# Range-based decoding must produce the same samples without retaining the
# source or the previously visited blocks on the native side.
wave_bytes = buffer.getvalue()
audio_reads = []
def read_wave(offset, count):
    audio_reads.append((offset, count))
    return wave_bytes[offset:offset + min(count, 11)]

audio_blocks = []
def visit_audio(block):
    audio_blocks.append(block["samples_f32_native"])
    assert block["sample_rate"] == 8000 and block["channels"] == 1
    return True

audio_summary = iivisualcodec.visit_audio_stream(len(wave_bytes), read_wave, 0, visit_audio,
                                                 max_block_bytes=1024)
assert audio_summary["complete"] and audio_summary["sample_frames"] == 4
assert b"".join(audio_blocks) == samples and len(audio_reads) > 1
stopped_audio = iivisualcodec.visit_audio_stream(len(wave_bytes), read_wave, 0, lambda block: False)
assert not stopped_audio["complete"] and stopped_audio["chunks"] == 1
try:
    iivisualcodec.visit_audio_stream(len(wave_bytes), read_wave, 0, lambda block: True,
                                    max_block_bytes=4)
except ValueError:
    pass
else:
    raise AssertionError("The streaming Python audio API ignored its block limit")
try:
    iivisualcodec.decode_audio(buffer.getvalue(), 0, decoded_bytes=4)
except Exception:
    pass
else:
    raise AssertionError("The Python audio API ignored its decoded byte limit")

# The Python adapter must encode owned frame and PCM snapshots into a video
# whose actual audio stream survives decoding.
rgba = bytes((255, 0, 0, 255)) * (16 * 16)
pcm = struct.pack("=3200f", *([0.25] * 3200))
movie = iivisualcodec.encode_video_with_audio([rgba, rgba], 16, 16, pcm, 48000, 2, 60)
streams = iivisualcodec.inspect_video_streams(movie)
assert streams["video"] == 1 and streams["audio"] == 1
decoded_audio = iivisualcodec.decode_audio(movie, 1)
samples = b"".join(chunk["samples_f32_native"] for chunk in decoded_audio["chunks"])
assert any(abs(value[0]) > 0.05 for value in struct.iter_unpack("=f", samples))

# A Python producer is invoked in order and need not retain earlier frames.
requested = []
def frame_at(index):
    requested.append(index)
    return rgba

sequence = iivisualcodec.encode_video_sequence(frame_at, 16, 16, 3, 60,
                                                samples_f32_native=pcm, sample_rate=48000, channels=2)
assert requested == [0, 1, 2]
assert iivisualcodec.inspect_video_streams(sequence)["audio"] == 1

# The Python adapter accepts explicitly supplied range reads and does not own a
# path or keep all decoded frames. Returned timestamps can be used for an
# exact, independent random-access read.
reads = []
def read_at(offset, count):
    reads.append((offset, count))
    return sequence[offset:offset + min(count, 41)]

info = iivisualcodec.inspect_video_stream(len(sequence), read_at)
assert info["width"] == 16 and info["height"] == 16 and info["audio_streams"] == 1
assert info["video_indices"] == [0] and info["audio_indices"] == [1]
frames = []
def visit(index, frame):
    frames.append((index, frame["pts"]))
    assert len(frame["rgba"]) == 16 * 16 * 4
    return True

summary = iivisualcodec.visit_video_stream(len(sequence), read_at, visit, max_frame_bytes=4096)
assert summary["complete"] and summary["frames"] == 3 and len(reads) > 1
assert iivisualcodec.read_video_frame_at_pts(len(sequence), read_at, frames[1][1])["pts"] == frames[1][1]
covering = iivisualcodec.read_video_frame_covering_pts(len(sequence), read_at, frames[1][1])
assert covering["pts"] == frames[1][1] and covering["next_pts"] == frames[2][1]
assert not covering["end_of_stream"]
last = iivisualcodec.read_video_frame_covering_pts(len(sequence), read_at, frames[2][1])
assert last["pts"] == frames[2][1] and last["next_pts"] is None and last["end_of_stream"]
stopped = iivisualcodec.visit_video_stream(len(sequence), read_at, lambda index, frame: False)
assert not stopped["complete"] and stopped["frames"] == 1
try:
    iivisualcodec.inspect_video_stream(len(sequence), lambda offset, count: "not bytes")
except ValueError as error:
    assert "bytes" in str(error)
else:
    raise AssertionError("A non-byte range reader was accepted")

try:
    iivisualcodec.encode_video_sequence(lambda index: b"bad", 16, 16, 2, 60)
except ValueError:
    pass
else:
    raise AssertionError("Invalid produced frames were accepted")

def fail_at_second(index):
    if index == 1:
        raise RuntimeError("frame unavailable")
    return rgba
try:
    iivisualcodec.encode_video_sequence(fail_at_second, 16, 16, 2, 60)
except ValueError as error:
    assert "frame unavailable" in str(error)
else:
    raise AssertionError("A frame producer failure was ignored")
