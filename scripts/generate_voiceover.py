#!/usr/bin/env python3
"""
Generate a gapless, dynamically modulated voiceover for the AtlasStore walkthrough video.

Uses Microsoft Azure Neural TTS via `edge-tts` with per-segment rate/pitch modulation
and FFmpeg audio processing (`silenceremove`, `acrossfade`, vocal EQ, `acompressor`,
and broadcast `loudnorm`) to eliminate dead-air gaps between phrases and segments.

Requirements:
    pip install edge-tts
    ffmpeg on PATH
"""

import asyncio
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import edge_tts

VOICE = "en-US-BrianMultilingualNeural"

# Each tuple: (id, rate, pitch, text)
SEGMENTS = [
    (
        "01_hook_problem",
        "+6%",
        "+2Hz",
        (
            "If you build a database with just an in-memory hash map, it feels fast, "
            "until the server crashes and wipes out your data, until records outgrow memory, "
            "until users ask for range or attribute queries, or until a single machine fails "
            "and takes the entire service offline. That is the exact systems engineering "
            "problem AtlasStore solves."
        ),
    ),
    (
        "02_what_it_is",
        "+4%",
        "+0Hz",
        (
            "AtlasStore is a lightweight, persistent, distributed key-value storage and query engine "
            "written completely from scratch in C plus plus twenty, with zero third-party library "
            "dependencies. Every data structure, storage component, network frame, and distributed "
            "protocol is implemented directly in clean, modular C plus plus."
        ),
    ),
    (
        "03_lsm_writes",
        "+5%",
        "+1Hz",
        (
            "On a single node, AtlasStore solves durability and write speed with an L S M tree storage engine. "
            "Every put, update, or delete first hits a C R C thirty-two checksummed Write-Ahead Log, "
            "so even an abrupt process crash recovers cleanly and truncates corrupted trailing bytes. "
            "Writes land in a dual-indexed mem-table backed by a custom Robin Hood hash map for constant-time lookups "
            "and a custom B-Plus tree for sorted prefix scans, range queries, and secondary attribute indexes. "
            "When memory reaches its threshold, AtlasStore flushes sorted records atomically to immutable binary "
            "S S tables on disk, and compacts them using a custom min-heap k-way merge that reclaims overwrites "
            "and deletion tombstones."
        ),
    ),
    (
        "04_reads_benchmarks",
        "+6%",
        "+3Hz",
        (
            "To solve slow disk reads, every S S table embeds a serialized Bloom filter that rejects missing keys "
            "with zero disk I O at a measured one percent false-positive rate, a sparse block index that jumps "
            "straight to one target block, and a thread-safe L R U buffer pool that caches hot blocks while "
            "bypassing compaction scans to prevent cache pollution. In reproducible benchmarks, single-node random "
            "S S table reads hit four hundred eighty-four thousand operations per second at a one point two seven "
            "microsecond median latency, with a seventy-eight point eight percent buffer pool hit ratio."
        ),
    ),
    (
        "05_concurrency_distributed",
        "+5%",
        "+1Hz",
        (
            "For concurrency and scale, each node runs a POSIX T C P server with length-prefixed binary framing "
            "and a bounded-queue thread pool that applies backpressure instead of running out of memory. "
            "Across the cluster, a router partitions keys across three storage nodes using sixty-four virtual nodes "
            "per server on a sixty-four-bit consistent hash ring, balancing key ownership around thirty-three percent "
            "per node. Every operation uses tunable Dynamo-style quorums with N equals three, W equals two, and R equals two. "
            "If Node three crashes, reads and writes keep succeeding on Nodes one and two while the router queues "
            "hinted handoffs. The moment Node three comes back online, health checks detect recovery, replay queued hints, "
            "and run anti-entropy peer sync so the node catches up automatically, while read repair heals stale replicas on the fly."
        ),
    ),
    (
        "06_rigor_closing",
        "+3%",
        "-1Hz",
        (
            "Nothing in AtlasStore is faked. All six unit, crash-recovery, concurrency, networking, and distributed "
            "test suites pass automatically in GitHub Actions across Release builds, AddressSanitizer with U B San, "
            "and ThreadSanitizer with zero data races and zero memory leaks. The documentation also openly analyzes "
            "real trade-offs, including why f-sync per write lowers throughput from twelve thousand five hundred to "
            "two hundred forty-six writes per second, why coarse-grained reader-writer locking limits in-memory "
            "multi-threaded write scaling, and why last-write-wins quorums deliver tunable eventual consistency "
            "rather than linearizability. Check out the repository, architecture diagrams, and reproducible benchmarks on GitHub."
        ),
    ),
]


def run_ffmpeg(args: list[str]) -> subprocess.CompletedProcess:
    cmd = ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error"] + args
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"ffmpeg failed ({res.returncode}): {res.stderr}")
    return res


async def synth_segment(text: str, rate: str, pitch: str, out_mp3: Path) -> None:
    last_err: Exception | None = None
    for attempt in range(5):
        try:
            kwargs = {"text": text, "voice": VOICE, "rate": rate}
            if pitch and pitch != "+0Hz":
                kwargs["pitch"] = pitch
            communicate = edge_tts.Communicate(**kwargs)
            await communicate.save(str(out_mp3))
            if out_mp3.exists() and out_mp3.stat().st_size > 1024:
                return
        except Exception as exc:
            last_err = exc
            print(f"  [retry {attempt + 1}/5] voice={VOICE} failed: {exc}")
            await asyncio.sleep(1.5 * (attempt + 1))
    raise RuntimeError(f"TTS synthesis failed after retries: {last_err}")


def probe_duration(media_path: Path) -> float:
    cmd = [
        "ffprobe",
        "-v",
        "error",
        "-show_entries",
        "format=duration",
        "-of",
        "default=noprint_wrappers=1:nokey=1",
        str(media_path),
    ]
    res = subprocess.run(cmd, capture_output=True, text=True, check=True)
    return float(res.stdout.strip())


async def build_voiceover(output_path: Path, timings_path: Path | None = None) -> list[dict]:
    if not shutil.which("ffmpeg"):
        raise RuntimeError("ffmpeg not found on PATH")

    output_path.parent.mkdir(parents=True, exist_ok=True)
    segment_timings: list[dict] = []

    with tempfile.TemporaryDirectory(prefix="atlas_tts_") as tmp:
        tmp_dir = Path(tmp)
        trimmed_wavs: list[Path] = []
        cursor = 0.0
        crossfade_s = 0.025

        for idx, (seg_id, rate, pitch, text) in enumerate(SEGMENTS):
            raw_mp3 = tmp_dir / f"{seg_id}_raw.mp3"
            trim_wav = tmp_dir / f"{seg_id}_trim.wav"
            print(f"[TTS] Synthesizing {seg_id} (rate={rate}, pitch={pitch})...")
            await synth_segment(text, rate, pitch, raw_mp3)
            await asyncio.sleep(0.5)

            # Trim leading/trailing silence and tighten any internal pauses > 0.14s so flow is continuous with zero dead air
            af = (
                "aresample=48000,"
                "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-42dB:"
                "stop_periods=-1:stop_duration=0.14:stop_threshold=-40dB:stop_silence=0.06,"
                "areverse,"
                "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-42dB,"
                "areverse"
            )
            run_ffmpeg(["-i", str(raw_mp3), "-ac", "1", "-ar", "48000", "-af", af, str(trim_wav)])
            dur = probe_duration(trim_wav)
            start_t = cursor if idx == 0 else max(0.0, cursor - crossfade_s)
            end_t = start_t + dur
            segment_timings.append(
                {"id": seg_id, "start": round(start_t, 3), "end": round(end_t, 3), "duration": round(dur, 3)}
            )
            cursor = end_t
            trimmed_wavs.append(trim_wav)

        # Stitch all segments with seamless 25ms crossfades (zero clicks, zero gaps)
        inputs: list[str] = []
        for w in trimmed_wavs:
            inputs += ["-i", str(w)]

        filter_parts: list[str] = []
        prev_label = "[0:a]"
        for idx in range(1, len(trimmed_wavs)):
            out_label = f"[cf{idx}]"
            filter_parts.append(f"{prev_label}[{idx}:a]acrossfade=d=0.025:c1=tri:c2=tri{out_label}")
            prev_label = out_label

        # Final mastering pass: subtle warmth EQ, smooth compression, broadcast loudness normalization
        master_chain = (
            f"{prev_label}"
            "highpass=f=80,"
            "equalizer=f=250:t=q:w=1.2:g=1.5,"
            "equalizer=f=3200:t=q:w=1.5:g=2.0,"
            "acompressor=threshold=-18dB:ratio=2.5:attack=15:release=120:makeup=2,"
            "loudnorm=I=-16:TP=-1.5:LRA=9"
            "[final]"
        )
        filter_parts.append(master_chain)
        filter_complex = ";".join(filter_parts)

        run_ffmpeg(
            inputs
            + [
                "-filter_complex",
                filter_complex,
                "-map",
                "[final]",
                "-c:a",
                "libmp3lame",
                "-b:a",
                "160k",
                str(output_path),
            ]
        )

    total_dur = probe_duration(output_path)
    if segment_timings:
        segment_timings[-1]["end"] = round(total_dur, 3)
        segment_timings[-1]["duration"] = round(total_dur - segment_timings[-1]["start"], 3)

    if timings_path is not None:
        timings_path.parent.mkdir(parents=True, exist_ok=True)
        timings_path.write_text(json.dumps({"total_duration": round(total_dur, 3), "segments": segment_timings}, indent=2), encoding="utf-8")

    # Verify duration and silence gaps with FFmpeg silencedetect
    probe = subprocess.run(
        [
            "ffmpeg",
            "-hide_banner",
            "-i",
            str(output_path),
            "-af",
            "silencedetect=noise=-38dB:d=0.30",
            "-f",
            "null",
            "-",
        ],
        capture_output=True,
        text=True,
    )
    silence_lines = [ln for ln in probe.stderr.splitlines() if "silence_" in ln or "Duration:" in ln]
    size_kb = output_path.stat().st_size / 1024.0
    print(f"\n[OK] Wrote {output_path} ({size_kb:.1f} KiB, {total_dur:.2f}s)")
    for ln in silence_lines:
        print("  ", ln.strip())
    return segment_timings


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    out = root / "docs" / "media" / "atlasstore_voiceover.mp3"
    timings = root / "docs" / "media" / "voiceover_timings.json"
    if len(sys.argv) > 1:
        out = Path(sys.argv[1])
    asyncio.run(build_voiceover(out, timings))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
