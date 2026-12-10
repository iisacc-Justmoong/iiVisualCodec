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
try:
    iivisualcodec.decode_audio(buffer.getvalue(), 0, decoded_bytes=4)
except Exception:
    pass
else:
    raise AssertionError("The Python audio API ignored its decoded byte limit")
