#!/usr/bin/env python3
"""Apply an offline PCM16 gain in place, preserving WAV chunks and metadata.

Usage: python3 Tools/Audio/amplify_wav.py path/to/sound.wav 2.0
Refuses malformed/unsupported WAVs and any sample clipping. Never apply the
same boost twice unintentionally: this changes the samples, not a gain tag.
"""

import argparse
import array
import math
import os
from pathlib import Path
import stat
import struct
import sys
import tempfile


def amplify(data: bytes, gain: float) -> tuple[bytes, int, int]:
    """Return modified RIFF bytes and absolute PCM peaks before/after gain."""
    if not math.isfinite(gain) or gain < 0:
        raise ValueError("Gain must be a finite, non-negative number")
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("Expected a little-endian RIFF/WAVE file")
    if struct.unpack_from("<I", data, 4)[0] + 8 != len(data):
        raise ValueError("RIFF length does not match the file length")

    chunks = {}
    position = 12
    while position < len(data):
        if position + 8 > len(data):
            raise ValueError("Truncated WAV chunk header")
        tag, size = struct.unpack_from("<4sI", data, position)
        begin, end = position + 8, position + 8 + size
        if end + (size & 1) > len(data):
            raise ValueError("Truncated WAV chunk or padding")
        if tag in (b"fmt ", b"data"):
            if tag in chunks:
                raise ValueError("Multiple format or data chunks are unsupported")
            chunks[tag] = (begin, end)
        position = end + (size & 1)

    if b"fmt " not in chunks or b"data" not in chunks:
        raise ValueError("WAV must contain format and data chunks")
    begin, end = chunks[b"fmt "]
    if end - begin < 16:
        raise ValueError("Truncated WAV format")
    encoding, channels, rate, byte_rate, alignment, bits = struct.unpack_from(
        "<HHIIHH", data, begin)
    if encoding != 1 or bits != 16:
        raise ValueError("Only uncompressed signed 16-bit PCM is supported")
    if not channels or not rate or alignment != channels * 2 or byte_rate != rate * alignment:
        raise ValueError("Invalid PCM channel/rate/alignment fields")
    begin, end = chunks[b"data"]
    if end <= begin or (end - begin) % alignment:
        raise ValueError("Empty or incomplete PCM frames")

    samples = array.array("h")
    samples.frombytes(data[begin:end])
    if sys.byteorder != "little":
        samples.byteswap()
    before = max(abs(value) for value in samples)
    after = 0
    for index, value in enumerate(samples):
        scaled = value * gain
        if not math.isfinite(scaled):
            raise ValueError("Gain would overflow a sample")
        sample = round(scaled)
        if not -32768 <= sample <= 32767:
            raise ValueError(f"Gain would clip sample {index}; file left unchanged")
        samples[index] = sample
        after = max(after, abs(sample))
    if sys.byteorder != "little":
        samples.byteswap()
    return data[:begin] + samples.tobytes() + data[end:], before, after


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path)
    parser.add_argument("gain", type=float, help="Linear amplitude multiplier, e.g. 2 = +6.02 dB")
    args = parser.parse_args()
    temporary = None
    try:
        path = args.file.resolve(strict=True)
        original_stat = path.stat()
        if not stat.S_ISREG(original_stat.st_mode):
            raise ValueError("Input must be a regular file")
        result, before, after = amplify(path.read_bytes(), args.gain)
        # Stage beside the source so os.replace remains atomic on its filesystem.
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=path.name + ".", suffix=".tmp", delete=False) as output:
            temporary = Path(output.name)
            output.write(result)
            output.flush()
            os.fsync(output.fileno())
        os.chmod(temporary, stat.S_IMODE(original_stat.st_mode))
        current_stat = path.stat()
        if (current_stat.st_ino, current_stat.st_size, current_stat.st_mtime_ns) != (
                original_stat.st_ino, original_stat.st_size, original_stat.st_mtime_ns):
            raise ValueError("Input changed during processing; refusing to overwrite it")
        os.replace(temporary, path)
        temporary = None
        print(f"{args.file}: gain x{args.gain:g}; PCM peak {before / 32768:.6f} -> {after / 32768:.6f}; no clipping")
    except (OSError, ValueError, OverflowError) as error:
        parser.exit(1, f"Error: {error}\n")
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
