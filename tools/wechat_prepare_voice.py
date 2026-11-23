"""Prepare a locally verified Tencent SILK artifact. No network or send capability."""
from __future__ import annotations

import argparse
import hashlib
import importlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

RATE = 24000
PACKET_MS = 20
HEADER = b"\x02#!SILK_V3"


def inspect_silk(data: bytes) -> dict:
    """Validate our 20 ms Tencent stream without pilk.get_duration's length parser."""
    if not data.startswith(HEADER):
        raise ValueError("Expected Tencent SILK header")
    position, frames = len(HEADER), 0
    while position < len(data):
        if position + 2 > len(data):
            raise ValueError("Truncated SILK packet length")
        size = struct.unpack_from("<H", data, position)[0]
        position += 2
        if size == 0 or size == 65535 or position + size > len(data):
            raise ValueError("Invalid or truncated SILK packet")
        position += size
        frames += 1
    if not frames:
        raise ValueError("Empty SILK stream")
    return {"packets": frames, "packet_ms": PACKET_MS,
            "duration_ms": frames * PACKET_MS, "bytes": len(data)}


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare(source: Path, output: Path, ffmpeg: str, codec_dir: Path | None = None,
            bitrate: int = 48000) -> dict:
    source, output = source.resolve(strict=True), output.resolve()
    if not source.is_file():
        raise ValueError("Input must be a regular audio file")
    if output.exists():
        raise FileExistsError("Output directory already exists; choose a new directory")
    if bitrate not in (24000, 32000, 40000, 48000):
        raise ValueError("Choose 24000, 32000, 40000 or 48000 bits/second")
    if codec_dir:
        sys.path.insert(0, str(codec_dir.resolve(strict=True)))
    pilk = importlib.import_module("pilk")
    if pilk.__version__ != "0.2.4":
        raise RuntimeError("This tool was verified with pilk==0.2.4")
    executable = shutil.which(ffmpeg)
    if not executable:
        raise FileNotFoundError("ffmpeg executable not found")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".voice-", dir=output.parent) as temporary:
        stage = Path(temporary)
        pcm, silk, decoded = stage / "audio.pcm", stage / "voice.silk", stage / "decoded.pcm"
        completed = subprocess.run(
            [executable, "-hide_banner", "-loglevel", "error", "-nostdin", "-y",
             "-i", str(source), "-map", "0:a:0", "-vn", "-t", "60.02",
             "-ar", str(RATE), "-ac", "1", "-f", "s16le", str(pcm)],
            capture_output=True, timeout=90, check=False)
        if completed.returncode:
            raise ValueError("ffmpeg could not decode input: " + completed.stderr.decode(errors="replace")[-1000:])
        size = pcm.stat().st_size
        if not size or size % 2:
            raise ValueError("Empty or invalid 16-bit PCM")
        original_samples = size // 2
        if original_samples > RATE * 60:
            raise ValueError("This preparer accepts at most 60 seconds; split explicitly")
        samples_per_packet = RATE * PACKET_MS // 1000
        padded_samples = math.ceil(original_samples / samples_per_packet) * samples_per_packet
        with pcm.open("ab") as stream:
            stream.write(b"\x00" * ((padded_samples - original_samples) * 2))
        encoder = pilk.SilkEncoder(pcm_rate=RATE, silk_rate=bitrate, max_rate=RATE,
                                   complexity=2, packet_size=PACKET_MS, packet_loss=0,
                                   use_dtx=False, use_in_band_fec=False)
        encoder.encode(str(pcm), str(silk), tencent=True)
        info = inspect_silk(silk.read_bytes())
        expected_ms = padded_samples * 1000 // RATE
        if info["duration_ms"] != expected_ms:
            raise ValueError("Encoded packet duration does not match padded PCM")
        pilk.decode(str(silk), str(decoded), pcm_rate=RATE)
        if decoded.stat().st_size != padded_samples * 2:
            raise ValueError("Decoded PCM duration does not match encoded stream")
        preview = stage / "preview.wav"
        with wave.open(str(preview), "wb") as wav:
            wav.setnchannels(1)
            wav.setsampwidth(2)
            wav.setframerate(RATE)
            wav.writeframes(decoded.read_bytes())
        manifest = {
            "schema_version": 1, "message_type": 34,
            "delivery_status": "not_sent", "native_voice_ready": False,
            "remaining": "Verified native type-34 sender/upload contract for WeChat 4.1.10.27",
            "codec": "pilk==0.2.4", "format": "tencent_silk_v3",
            "pcm_rate": RATE, "channels": 1, "sample_width": 2,
            "target_bitrate_bps": bitrate, "complexity": 2,
            "effective_bitrate_bps": round((info["bytes"] - len(HEADER) - info["packets"]*2)*8000/info["duration_ms"]),
            "processing": "source -> PCM 24k mono -> SILK; no MP3, gain, denoise or trimming",
            "source_sha256": sha256(source), "source_duration_ms": original_samples * 1000 / RATE,
            "padding_samples": padded_samples - original_samples,
            **info,
            "files": {name: {"sha256": sha256(stage / name), "bytes": (stage / name).stat().st_size}
                      for name in ["voice.silk", "preview.wav"]},
            "roundtrip_decoded": True,
        }
        (stage / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        pcm.unlink()
        decoded.unlink()
        # rename does not replace an existing directory on Windows.
        stage.rename(output)
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--codec-dir", type=Path)
    parser.add_argument("--bitrate", type=int, choices=(24000, 32000, 40000, 48000), default=48000)
    args = parser.parse_args()
    try:
        result = prepare(args.input, args.output_dir, args.ffmpeg, args.codec_dir, args.bitrate)
    except Exception as error:
        print(json.dumps({"ok": False, "error": str(error)}, ensure_ascii=False), file=sys.stderr)
        return 1
    print(json.dumps({"ok": True, "output": str(args.output_dir.resolve()), **result}, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
