#!/usr/bin/env python3
"""
Render the 1080p Full-HD AtlasStore walkthrough MP4 video synchronized beat-for-beat
with the gapless modulated voiceover (`docs/media/atlasstore_voiceover.mp3`).

Draws 12 high-contrast dark-mode technical slides (architecture diagrams, WAL/SSTable
binary layouts, consistent hash ring, real measured benchmark charts, live 3-node CLI
session, and verified CI results) using Pillow + NumPy, then encodes H.264/AAC MP4
with smooth FFmpeg xfade transitions.

Requirements:
    pip install pillow numpy edge-tts
    ffmpeg and ffprobe on PATH
"""

import asyncio
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

# Allow importing generate_voiceover from same folder
sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_voiceover as gv  # noqa: E402

W, H = 1920, 1080

# Color palette (modern systems-engineering dark theme)
BG = (11, 16, 28)
BG_CARD = (20, 28, 46)
BG_CARD_ALT = (26, 36, 58)
BORDER = (48, 66, 102)
TEXT = (241, 245, 249)
MUTED = (148, 163, 184)
ACCENT = (56, 189, 248)       # Cyan
ACCENT_2 = (129, 140, 248)    # Indigo
GREEN = (52, 211, 153)        # Emerald
AMBER = (251, 191, 36)        # Amber
RED = (248, 113, 113)         # Coral red
PURPLE = (192, 132, 252)      # Violet


def load_font(name: str, size: int) -> ImageFont.FreeTypeFont:
    candidates = {
        "bold": [
            r"C:\Windows\Fonts\segoeuib.ttf",
            r"C:\Windows\Fonts\arialbd.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        ],
        "regular": [
            r"C:\Windows\Fonts\segoeui.ttf",
            r"C:\Windows\Fonts\arial.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        ],
        "mono": [
            r"C:\Windows\Fonts\consola.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        ],
        "mono_bold": [
            r"C:\Windows\Fonts\consolab.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
        ],
    }
    for path in candidates[name]:
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


F_HERO = load_font("bold", 64)
F_TITLE = load_font("bold", 48)
F_SUB = load_font("regular", 26)
F_H2 = load_font("bold", 30)
F_H3 = load_font("bold", 24)
F_BODY = load_font("regular", 23)
F_SMALL = load_font("regular", 19)
F_MONO = load_font("mono", 21)
F_MONO_B = load_font("mono_bold", 22)
F_MONO_SM = load_font("mono", 18)
F_METRIC = load_font("bold", 50)


def new_canvas(chapter_tag: str, title: str, subtitle: str, step_idx: int, total_steps: int) -> tuple[Image.Image, ImageDraw.ImageDraw]:
    img = Image.new("RGB", (W, H), BG)
    draw = ImageDraw.Draw(img)

    # Subtle background grid
    for x in range(0, W, 64):
        draw.line([(x, 0), (x, H)], fill=(18, 25, 42), width=1)
    for y in range(0, H, 64):
        draw.line([(0, y), (W, y)], fill=(18, 25, 42), width=1)

    # Top accent glow bar
    draw.rectangle([0, 0, W, 6], fill=ACCENT)

    # Chapter pill
    pill_text = f"  {chapter_tag}  "
    bbox = draw.textbbox((0, 0), pill_text, font=F_MONO_B)
    pw = bbox[2] - bbox[0] + 20
    draw.rounded_rectangle([80, 42, 80 + pw, 84], radius=18, fill=(22, 46, 74), outline=ACCENT, width=2)
    draw.text((90, 50), pill_text, font=F_MONO_B, fill=ACCENT)

    # Top right branding
    brand = "AtlasStore  |  C++20 Distributed Storage & Query Engine"
    bb = draw.textbbox((0, 0), brand, font=F_SMALL)
    draw.text((W - 80 - (bb[2] - bb[0]), 52), brand, font=F_SMALL, fill=MUTED)

    # Title & subtitle
    draw.text((80, 102), title, font=F_TITLE, fill=TEXT)
    draw.text((80, 164), subtitle, font=F_SUB, fill=MUTED)

    # Footer progress bar
    draw.rectangle([0, H - 56, W, H], fill=(14, 20, 34))
    draw.line([(0, H - 56), (W, H - 56)], fill=BORDER, width=1)
    prog_w = int((W - 160) * (step_idx / total_steps))
    draw.rounded_rectangle([80, H - 34, W - 80, H - 22], radius=6, fill=(30, 41, 59))
    draw.rounded_rectangle([80, H - 34, 80 + max(18, prog_w), H - 22], radius=6, fill=ACCENT)
    draw.text((80, H - 52), f"Scene {step_idx} / {total_steps}", font=F_MONO_SM, fill=MUTED)
    gh_txt = "github.com/Pranavee-GP/AtlasStore"
    gb = draw.textbbox((0, 0), gh_txt, font=F_MONO_SM)
    draw.text((W - 80 - (gb[2] - gb[0]), H - 52), gh_txt, font=F_MONO_SM, fill=ACCENT)

    return img, draw


def draw_card(draw: ImageDraw.ImageDraw, xy: tuple[int, int, int, int], outline=BORDER, fill=BG_CARD, radius=18, width=2):
    draw.rounded_rectangle(xy, radius=radius, fill=fill, outline=outline, width=width)


def draw_wrapped(draw: ImageDraw.ImageDraw, x: int, y: int, text: str, font, fill, max_w: int, line_gap: int = 8) -> int:
    words = text.split()
    line = ""
    cy = y
    for w in words:
        test = (line + " " + w).strip()
        if draw.textbbox((0, 0), test, font=font)[2] <= max_w:
            line = test
        else:
            if line:
                draw.text((x, cy), line, font=font, fill=fill)
                cy += draw.textbbox((0, 0), line, font=font)[3] + line_gap
            line = w
    if line:
        draw.text((x, cy), line, font=font, fill=fill)
        cy += draw.textbbox((0, 0), line, font=font)[3] + line_gap
    return cy


def draw_arrow_right(draw: ImageDraw.ImageDraw, x1: int, y: int, x2: int, color=ACCENT):
    draw.line([(x1, y), (x2 - 12, y)], fill=color, width=4)
    draw.polygon([(x2, y), (x2 - 16, y - 9), (x2 - 16, y + 9)], fill=color)


def draw_arrow_down(draw: ImageDraw.ImageDraw, x: int, y1: int, y2: int, color=ACCENT):
    draw.line([(x, y1), (x, y2 - 12)], fill=color, width=4)
    draw.polygon([(x, y2), (x - 9, y2 - 16), (x + 9, y2 - 16)], fill=color)


# --- 12 Slides (2 per voiceover segment) ---

def slide_01_problem_hook() -> Image.Image:
    img, d = new_canvas("01 / THE PROBLEM", "Why Naive In-Memory Key-Value Stores Fail", "A plain hash map works until real production failure modes hit.", 1, 12)

    cards = [
        ("1. Crash = Total Data Loss", RED, "Unflushed RAM vanishes on process crash or power loss. Partial disk writes corrupt files."),
        ("2. Outgrows RAM & Slow Random I/O", AMBER, "Updating keys in place across disk causes random I/O bottlenecks that choke throughput."),
        ("3. No Range or Attribute Queries", PURPLE, "Hash tables only answer exact GET(key). They cannot serve SCAN, RANGE, or team=storage."),
        ("4. Single Point of Failure", RED, "One node outage takes the entire service offline; modulo sharding breaks on scaling."),
    ]
    coords = [
        (80, 240, 930, 580),
        (990, 240, 1840, 580),
        (80, 620, 930, 960),
        (990, 620, 1840, 960),
    ]
    for (title, color, body), box in zip(cards, coords):
        draw_card(d, box, outline=color, width=3)
        d.rectangle([box[0] + 2, box[1] + 2, box[0] + 14, box[3] - 2], fill=color)
        d.text((box[0] + 42, box[1] + 38), title, font=F_H2, fill=color)
        draw_wrapped(d, box[0] + 42, box[1] + 105, body, F_SUB, TEXT, box[2] - box[0] - 80, line_gap=12)
    return img


def slide_02_problem_to_solution() -> Image.Image:
    img, d = new_canvas("01 / THE SOLUTION", "AtlasStore: End-to-End Problem -> Solution Matrix", "Every systems failure mode mapped to a working, tested C++20 mechanism.", 2, 12)

    rows = [
        ("Crash Durability", "CRC-32 Write-Ahead Log (WAL) + corrupt-tail truncation", "fork() + _exit() verified"),
        ("Slow Random Writes", "LSM-Tree: MemTable -> atomic SSTables + MinHeap Compaction", "12.5k PUTs/s (BATCH)"),
        ("Slow Disk Reads", "Bloom Filter (1% FPR) + Sparse Index + LRU BufferPool", "484.5k GETs/s, 1.27 us p50"),
        ("No Scans / Queries", "Custom Robin Hood HashMap + B+ Tree + Secondary Index", "56.7 us / 1000-key range"),
        ("Concurrency & Crashes", "Bounded ThreadPool backpressure + RW locks + POSIX TCP", "0 races (TSan) / 0 leaks"),
        ("Node Outage & Scale", "64-vnode Consistent Hash Ring + Quorum (N=3, W=2, R=2)", "Auto hint replay & sync"),
    ]
    y = 230
    # Header row
    draw_card(d, (80, y, 1840, y + 64), fill=(26, 40, 68), outline=ACCENT)
    d.text((110, y + 18), "PROBLEM", font=F_H3, fill=ACCENT)
    d.text((490, y + 18), "ATLASSTORE C++20 SOLUTION", font=F_H3, fill=ACCENT)
    d.text((1440, y + 18), "VERIFIED RESULT", font=F_H3, fill=GREEN)
    y += 80

    for idx, (prob, sol, res) in enumerate(rows):
        fill = BG_CARD if idx % 2 == 0 else BG_CARD_ALT
        draw_card(d, (80, y, 1840, y + 96), fill=fill, outline=BORDER)
        d.text((110, y + 32), prob, font=F_H3, fill=RED)
        d.text((490, y + 32), sol, font=F_BODY, fill=TEXT)
        d.text((1440, y + 32), res, font=F_MONO_B, fill=GREEN)
        y += 110
    return img


def slide_03_layered_arch() -> Image.Image:
    img, d = new_canvas("02 / ARCHITECTURE", "Modular Layered System Architecture", "Clean separation from CLI client down to POSIX disk & distributed quorum routing.", 3, 12)

    layers = [
        ("CLIENT LAYER", "atlas_cli (REPL & One-Shot)   |   TcpClient C++20 SDK", ACCENT),
        ("NETWORK & CONCURRENCY", "TcpServer (POSIX sockets, poll timeouts)  +  ConnectionManager  +  Bounded ThreadPool", ACCENT_2),
        ("ROUTING LAYER", "RequestRouter  ->  IRequestHandler (LocalRequestHandler  OR  ClusterRouter)", PURPLE),
        ("STORAGE ENGINE (LSM-TREE)", "WALManager (CRC32)  |  MemTable  |  SSTables  |  Compaction  |  BufferPool  |  IndexManager", GREEN),
        ("POSIX DISK STORAGE", "atlas.wal   +   sst_00000001.sst ... (atomic .tmp -> fsync -> rename)", AMBER),
    ]
    y = 230
    for i, (name, desc, col) in enumerate(layers):
        draw_card(d, (160, y, 1760, y + 114), outline=col, width=3)
        d.rectangle([162, y + 2, 176, y + 112], fill=col)
        d.text((205, y + 20), name, font=F_H3, fill=col)
        d.text((205, y + 60), desc, font=F_BODY, fill=TEXT)
        if i < len(layers) - 1:
            draw_arrow_down(d, W // 2, y + 116, y + 150, color=col)
        y += 152
    return img


def slide_04_data_structures() -> Image.Image:
    img, d = new_canvas("02 / ZERO-DEPENDENCY C++20", "Six Core Data Structures Built From Scratch", "No external libraries: pure C++20 STL + POSIX APIs with RAII and smart pointers.", 4, 12)

    ds_items = [
        ("HashMap<K, V>", ACCENT, "Robin Hood open addressing + backward-shift deletion. 22.95M gets/s (0.04 us)."),
        ("BPlusTree<K, V, 32>", GREEN, "Balanced tree with split/borrow/merge & linked leaves. 1000-key scan in 56.7 us."),
        ("LruCache<K, V>", AMBER, "Doubly-linked list + HashMap O(1) eviction cache powering BufferPool (28.2M ops/s)."),
        ("BloomFilter", PURPLE, "Kirsch-Mitzenmacher double hashing + binary serialization. Exact 1.00% empirical FPR."),
        ("MinHeap<T>", ACCENT_2, "Contiguous binary heap driving k-way sorted SSTable compaction (20.7M pairs/s)."),
        ("ConsistentHashRing", GREEN, "64-bit FNV-1a + fmix64 ring with 64 virtual nodes/server (15.1M lookups/s)."),
    ]
    for i, (name, col, desc) in enumerate(ds_items):
        r, c = divmod(i, 3)
        x1 = 80 + c * 595
        y1 = 245 + r * 355
        x2, y2 = x1 + 565, y1 + 320
        draw_card(d, (x1, y1, x2, y2), outline=col, width=3)
        d.text((x1 + 32, y1 + 32), name, font=F_MONO_B, fill=col)
        d.line([(x1 + 32, y1 + 78), (x2 - 32, y1 + 78)], fill=BORDER, width=2)
        draw_wrapped(d, x1 + 32, y1 + 102, desc, F_BODY, TEXT, 500, line_gap=10)
    return img


def slide_05_wal_write_path() -> Image.Image:
    img, d = new_canvas("03 / STORAGE INTERNALS — WRITE PATH", "Append-Only WAL Durability & Dual-Indexed MemTable", "Every mutation is checksummed and logged before touching in-memory structures.", 5, 12)

    # Top flow boxes
    boxes = [
        (80, 250, 390, 440, "1. Client Write", "PUT / UPDATE / DELETE\nValidation + Monotonic TS", ACCENT),
        (450, 250, 860, 440, "2. WALManager", "CRC-32 + write() + SyncPolicy\n(ALWAYS / BATCH / NONE)", RED),
        (920, 250, 1360, 440, "3. MemTable", "HashMap (O(1) point)\n+ BPlusTree (ordered scan)", GREEN),
        (1420, 250, 1840, 440, "4. IndexManager", "Parses k=v;... & flat JSON\nComposite B+ Tree Index", PURPLE),
    ]
    for x1, y1, x2, y2, title, sub, col in boxes:
        draw_card(d, (x1, y1, x2, y2), outline=col, width=3)
        d.text((x1 + 26, y1 + 28), title, font=F_H3, fill=col)
        d.text((x1 + 26, y1 + 82), sub, font=F_BODY, fill=TEXT)
    draw_arrow_right(d, 392, 345, 448, ACCENT)
    draw_arrow_right(d, 862, 345, 918, RED)
    draw_arrow_right(d, 1362, 345, 1418, GREEN)

    # WAL Binary Format layout
    draw_card(d, (80, 510, 1840, 950), outline=AMBER, width=2)
    d.text((120, 540), "WAL Binary Record Format (33-Byte Fixed Header + Payload)", font=F_H2, fill=AMBER)

    fields = [
        ("magic\n4B 'ATWL'", 180, ACCENT),
        ("crc32\n4B IEEE", 170, RED),
        ("lsn\n8B seq", 170, GREEN),
        ("op\n1B", 110, PURPLE),
        ("timestamp\n8B micros", 200, ACCENT_2),
        ("key_len\n4B", 150, AMBER),
        ("val_len\n4B", 150, AMBER),
        ("key bytes\n(klen)", 270, TEXT),
        ("value bytes\n(vlen)", 280, TEXT),
    ]
    fx = 120
    for label, fw, col in fields:
        draw_card(d, (fx, 610, fx + fw - 8, 745), fill=BG_CARD_ALT, outline=col, radius=10)
        d.text((fx + 14, 640), label, font=F_MONO_SM, fill=col)
        fx += fw

    d.text((120, 790), "Crash Recovery Proof (tests/test_crash_recovery.cpp):", font=F_H3, fill=GREEN)
    d.text((120, 835), "- Real POSIX fork() + hard _exit(99) child kill without destructors or close()", font=F_BODY, fill=TEXT)
    d.text((120, 875), "- Corrupt/partial trailing bytes detected via CRC-32, truncated with ftruncate() + fsync(), 100% state recovered", font=F_BODY, fill=TEXT)
    return img


def slide_06_sstable_compaction() -> Image.Image:
    img, d = new_canvas("03 / SSTABLES & COMPACTION", "Immutable Binary SSTables & MinHeap k-Way Compaction", "Atomic disk flushes and zero-data-loss compaction keep disk space & read cost bounded.", 6, 12)

    # Left: SSTable Binary Layout
    draw_card(d, (80, 240, 910, 955), outline=ACCENT, width=3)
    d.text((120, 272), "Immutable SSTable Binary Layout", font=F_H2, fill=ACCENT)
    sections = [
        ("Data Blocks (Sorted Entries)", "Length-prefixed [klen][vlen][tombstone][ts][key][val]", GREEN, 128),
        ("Sparse Index Block", "1 entry per N keys -> (first_key, block_offset, block_size)", ACCENT_2, 104),
        ("Serialized Bloom Filter Block", "[bit_count: 8B][hash_count: 4B][bitset bytes]", PURPLE, 104),
        ("64-Byte CRC-32 Footer", "Section offsets + entry_count + min/max ts + 'ATSS' + CRC32", AMBER, 108),
    ]
    sy = 335
    for title, desc, col, sh in sections:
        draw_card(d, (120, sy, 870, sy + sh), fill=BG_CARD_ALT, outline=col, radius=12)
        d.text((146, sy + 16), title, font=F_H3, fill=col)
        draw_wrapped(d, 146, sy + 54, desc, F_SMALL, TEXT, 690)
        sy += sh + 16
    d.text((120, 895), "Atomic Publish: write .tmp -> fsync(fd) -> rename() -> fsync(dir)", font=F_MONO_SM, fill=GREEN)

    # Right: MinHeap Compaction
    draw_card(d, (960, 240, 1840, 955), outline=GREEN, width=3)
    d.text((1000, 272), "MinHeap k-Way Merge Compaction", font=F_H2, fill=GREEN)

    for i, label in enumerate(["SSTable #4\n(Newest)", "SSTable #3", "SSTable #2", "SSTable #1\n(Oldest)"]):
        bx = 1000 + i * 202
        draw_card(d, (bx, 345, bx + 186, 445), fill=BG_CARD_ALT, outline=ACCENT, radius=10)
        d.text((bx + 24, 370 if "\n" in label else 382), label, font=F_MONO_SM, fill=TEXT)
        draw_arrow_down(d, bx + 93, 447, 515, ACCENT)

    draw_card(d, (1080, 520, 1720, 640), fill=(24, 52, 48), outline=GREEN, width=3)
    d.text((1125, 545), "atlas::MinHeap<(key ASC, ts DESC, rank ASC)>", font=F_MONO_B, fill=GREEN)
    d.text((1165, 588), "Bypass BufferPool to prevent LRU cache pollution", font=F_SMALL, fill=TEXT)
    draw_arrow_down(d, 1400, 642, 710, GREEN)

    draw_card(d, (1040, 715, 1760, 915), fill=BG_CARD_ALT, outline=AMBER, width=3)
    d.text((1075, 742), "Compacted Output SSTable #5", font=F_H3, fill=AMBER)
    d.text((1075, 788), "- Keeps only latest version of overwritten keys", font=F_BODY, fill=TEXT)
    d.text((1075, 826), "- Drops deletion tombstones safely on full merge", font=F_BODY, fill=TEXT)
    d.text((1075, 864), "- Swaps active readers before unlinking old files", font=F_BODY, fill=TEXT)
    return img


def slide_07_read_path() -> Image.Image:
    img, d = new_canvas("04 / READ ACCELERATION", "Fast Disk Read Path: Bloom + Sparse Index + LRU Cache", "Eliminates unnecessary disk I/O for both missing keys and hot working sets.", 7, 12)

    stages = [
        ("1. MemTable", "HashMap O(1) avg\nshared_lock concurrent", ACCENT),
        ("2. BloomFilter", "1.00% FPR in RAM\nRejects misses: 0 I/O", PURPLE),
        ("3. Sparse Index", "Binary search in RAM\nPinpoints 1 data block", ACCENT_2),
        ("4. LRU BufferPool", "78.79% cache hit ratio\nZero-copy shared_ptr", GREEN),
        ("5. POSIX pread()", "Stateless thread-safe\noffset read on miss", AMBER),
    ]
    x = 70
    for i, (t, desc, col) in enumerate(stages):
        draw_card(d, (x, 280, x + 318, 520), outline=col, width=3)
        d.text((x + 24, 314), t, font=F_H3, fill=col)
        d.text((x + 24, 376), desc, font=F_BODY, fill=TEXT)
        if i < len(stages) - 1:
            draw_arrow_right(d, x + 320, 400, x + 362, col)
        x += 365

    # Bottom highlight strip
    draw_card(d, (80, 595, 1840, 945), outline=GREEN, width=2)
    d.text((120, 628), "Why This Architecture Delivers Sub-2 Microsecond Median Reads", font=F_H2, fill=GREEN)

    bullets = [
        ("Zero Disk I/O on Absent Keys:", "Bloom filter rejects ~99% of negative SSTable probes in ~70 nanoseconds using only ~9.6 bits/key."),
        ("Lock-Free Positional Reads:", "SSTableReader uses POSIX pread() on immutable files, allowing concurrent reader threads without offset locks."),
        ("Cache Pollution Protection:", "Sequential compaction scans explicitly bypass BufferPool so background merges never evict hot blocks."),
        ("Ordered & Secondary Queries:", "SCAN, QUERY RANGE, and QUERY INDEX merge MemTable + SSTables with MinHeap to respect tombstones."),
    ]
    by = 694
    for lead, body in bullets:
        d.text((120, by), f"- {lead}", font=F_H3, fill=ACCENT)
        lw = d.textbbox((0, 0), f"- {lead} ", font=F_H3)[2]
        d.text((120 + lw, by + 2), body, font=F_BODY, fill=TEXT)
        by += 58
    return img


def slide_08_benchmarks() -> Image.Image:
    img, d = new_canvas("04 / MEASURED PERFORMANCE", "Real Reproducible Benchmarks (Ubuntu 24.04, GCC 13 -O2)", "Zero synthetic or estimated numbers — measured directly via ./build/atlas_bench.", 8, 12)

    # Top KPI cards
    kpis = [
        ("484,511", "SSTable Random GETs / sec", "p50 = 1.27 us  |  78.79% cache hit", GREEN),
        ("12,538", "Durable BATCH PUTs / sec", "p50 = 2.89 us  |  fsync every 64 ops", ACCENT),
        ("22.95M", "Custom HashMap GETs / sec", "0.04 us/op  |  Robin Hood probing", PURPLE),
        ("1.00%", "Empirical Bloom Filter FPR", "59.9 KiB for 50,000 keys", AMBER),
    ]
    for i, (num, label, sub, col) in enumerate(kpis):
        x1 = 80 + i * 448
        draw_card(d, (x1, 235, x1 + 422, 435), outline=col, width=3)
        d.text((x1 + 28, 260), num, font=F_METRIC, fill=col)
        d.text((x1 + 28, 330), label, font=F_H3, fill=TEXT)
        d.text((x1 + 28, 376), sub, font=F_SMALL, fill=MUTED)

    # Horizontal bar chart of Data Structure & Engine Throughput
    draw_card(d, (80, 475, 1840, 955), outline=BORDER, width=2)
    d.text((120, 505), "Measured Data Structure & Storage Engine Throughput", font=F_H2, fill=TEXT)

    bars = [
        ("LruCache<int,int>(4096)", 28.24, 30.0, "28.24M ops/s (0.04 us)", AMBER),
        ("HashMap<string,int> get", 22.95, 30.0, "22.95M ops/s (0.04 us)", ACCENT),
        ("MinHeap<int> push+pop", 20.69, 30.0, "20.69M pairs/s (0.05 us)", ACCENT_2),
        ("ConsistentHashRing (64 vnodes)", 15.06, 30.0, "15.06M lookups/s", GREEN),
        ("BloomFilter probe (50k absent)", 14.28, 30.0, "14.28M probes/s (1.00% FPR)", PURPLE),
        ("BPlusTree<string,int,32> get", 10.04, 30.0, "10.04M ops/s (range 56.7 us)", GREEN),
    ]
    by = 570
    for label, val, vmax, tag, col in bars:
        d.text((120, by + 6), label, font=F_MONO_B, fill=TEXT)
        bar_x = 580
        bar_max_w = 820
        bw = max(16, int(bar_max_w * (val / vmax)))
        d.rounded_rectangle([bar_x, by + 4, bar_x + bar_max_w, by + 38], radius=8, fill=(24, 34, 54))
        d.rounded_rectangle([bar_x, by + 4, bar_x + bw, by + 38], radius=8, fill=col)
        d.text((bar_x + bar_max_w + 24, by + 6), tag, font=F_MONO, fill=col)
        by += 60
    return img


def slide_09_consistent_hash_cluster() -> Image.Image:
    img, d = new_canvas("05 / DISTRIBUTED ARCHITECTURE", "3-Node Cluster, 64-Vnode Consistent Hashing & Quorums", "Dynamo-inspired partitioning and fault-tolerant replication over POSIX TCP.", 9, 12)

    # Left: Drawn Consistent Hash Ring
    draw_card(d, (80, 235, 920, 955), outline=ACCENT, width=2)
    d.text((120, 265), "64-Bit Consistent Hash Ring (192 Virtual Nodes)", font=F_H2, fill=ACCENT)

    cx, cy, r = 500, 610, 225
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=BORDER, width=10)

    node_colors = [("node1", ACCENT, "33.79%"), ("node2", GREEN, "30.67%"), ("node3", AMBER, "35.55%")]
    # Draw 24 representative vnode dots around the ring
    for i in range(24):
        ang = (2 * math.pi * i / 24) - math.pi / 2
        vx = cx + int(r * math.cos(ang))
        vy = cy + int(r * math.sin(ang))
        _, col, _ = node_colors[(i * 7 + 1) % 3]
        d.ellipse([vx - 9, vy - 9, vx + 9, vy + 9], fill=col, outline=BG, width=2)

    d.text((cx - 115, cy - 35), "Preference List", font=F_H3, fill=TEXT)
    d.text((cx - 120, cy + 5), "[node2, node3, node1]", font=F_MONO, fill=GREEN)

    # Legend at bottom of ring card
    lx = 135
    for nid, col, share in node_colors:
        d.ellipse([lx, 892, lx + 20, 912], fill=col)
        d.text((lx + 30, 888), f"{nid}: {share}", font=F_MONO_B, fill=col)
        lx += 245

    # Right: Quorum & Cluster Topology
    draw_card(d, (960, 235, 1840, 580), outline=GREEN, width=2)
    d.text((1000, 260), "Tunable Quorum Replication (N=3, W=2, R=2)", font=F_H2, fill=GREEN)
    q_lines = [
        ("Write Quorum (W = 2):", "Succeeds if >= 2/3 replicas ack; failed replicas get queued hints."),
        ("Read Quorum (R = 2):", "Reads >= 2 replicas, picks highest LWW timestamp, runs Read Repair."),
        ("Quorum Overlap (W+R > N):", "Guarantees read/write replica overlap while surviving 1 outage."),
        ("Loopback TCP Perf:", "Quorum PUT: 1,214 ops/s (490 us) | GET: 2,082 ops/s (416 us)."),
    ]
    qy = 315
    for lead, desc in q_lines:
        d.text((1000, qy), lead, font=F_H3, fill=ACCENT)
        d.text((1000, qy + 30), desc, font=F_SMALL, fill=TEXT)
        qy += 64

    draw_card(d, (960, 608, 1840, 955), outline=PURPLE, width=2)
    d.text((1000, 634), "Bounded Concurrency & Backpressure", font=F_H2, fill=PURPLE)
    c_lines = [
        "- Bounded FIFO ThreadPool rejects overload cleanly (UNAVAILABLE)",
        "- Length-prefixed TCP framing with poll() timeouts & MSG_NOSIGNAL",
        "- ConnectionManager enforces limits and unblocks workers on stop",
        "- Abrupt disconnects & partial headers handled with zero FD leaks",
    ]
    cy2 = 696
    for ln in c_lines:
        d.text((1000, cy2), ln, font=F_BODY, fill=TEXT)
        cy2 += 60
    return img


def slide_10_failover_cli() -> Image.Image:
    img, d = new_canvas("05 / LIVE FAILOVER & RECOVERY", "Node Outage, Hinted Handoff, Read Repair & Live CLI", "Verified end-to-end across 3 live TCP storage nodes + ClusterRouter.", 10, 12)

    # Terminal window
    draw_card(d, (80, 235, 1840, 955), fill=(9, 13, 23), outline=ACCENT, width=3)
    d.rectangle([82, 237, 1838, 285], fill=(22, 32, 52))
    for i, col in enumerate([RED, AMBER, GREEN]):
        d.ellipse([106 + i * 28, 253, 122 + i * 28, 269], fill=col)
    d.text((210, 250), "atlas_cli  ->  atlas_router (:7000)  ->  [node1 :7001, node2 :7002, node3 :7003]", font=F_MONO_SM, fill=MUTED)

    lines = [
        ("$ atlas_cli --port 7000 --cmd 'HEALTH'", ACCENT),
        ("node1=UP  node2=UP  node3=UP", GREEN),
        ("$ atlas_cli --port 7000 --cmd 'PUT emp:001 \"team=storage;role=sde\"'", ACCENT),
        ("OK   # Replicated to 3/3 nodes (W=2 satisfied)", TEXT),
        ("$ atlas_cli --port 7000 --cmd 'QUERY team=storage'", ACCENT),
        ("emp:001 => team=storage;role=sde", TEXT),
        ("# --- Simulate Node 3 Crash (node3->stop()) ---", RED),
        ("$ atlas_cli --port 7000 --cmd 'UPDATE emp:001 \"team=storage;role=senior_sde\"'", ACCENT),
        ("OK   # Node1 & Node2 ack (W=2); Hint queued for Node3 in RecoveryManager", AMBER),
        ("$ atlas_cli --port 7000 --cmd 'DELETE emp:002'", ACCENT),
        ("OK   # Tombstone replicated to Node1 & Node2; Delete hint queued for Node3", AMBER),
        ("# --- Restart Node 3 -> Health probe detects UP transition ---", GREEN),
        ("[RecoveryManager] Replaying queued hints + SYNC_EXPORT anti-entropy peer sync -> node3", GREEN),
        ("[ReadRepair]      Stale replica detected on GET -> repaired to latest LWW timestamp", PURPLE),
        ("[Verified]        node3 local DB matches cluster 100% (test_distributed PASSED)", GREEN),
    ]
    ty = 308
    for text, col in lines:
        d.text((116, ty), text, font=F_MONO, fill=col)
        ty += 41
    return img


def slide_11_ci_sanitizers() -> Image.Image:
    img, d = new_canvas("06 / VERIFICATION & CI", "GitHub Actions CI: Release, ASan+UBSan & ThreadSanitizer", "Every documented feature maps to working C++20 code and an automated passing test.", 11, 12)

    jobs = [
        ("build-and-test  (PASSED — 1m 28s)", GREEN, [
            "CMake C++20 Release build (-Wall -Wextra -Wpedantic, 0 warnings)",
            "All 6 CTest suites: 19 / 19 tests passing",
            "Includes hard fork() + _exit(99) crash recovery & 3-node failover tests",
            "Reproducible atlas_bench smoke run executed on every push",
        ]),
        ("tsan — ThreadSanitizer  (PASSED — 1m 26s)", ACCENT, [
            "8-thread simultaneous PUT / UPDATE / GET / SCAN / QUERY / flush / compact",
            "Concurrent multi-client TCP server & abrupt disconnect stress test",
            "Zero data races, zero deadlocks, zero thread shutdown leaks",
            "Executed via setarch -R for Linux 6.6+ ASLR compatibility",
        ]),
        ("asan-ubsan — ASan + UBSan  (PASSED — 3m 25s)", PURPLE, [
            "Data structures, storage engine, concurrency, networking & 3-node cluster",
            "Zero memory leaks, zero heap/stack buffer overflows",
            "Zero undefined behavior across 9,300+ lines of C++20",
            "RAII ownership verified across file descriptors, sockets & threads",
        ]),
    ]
    y = 240
    for title, col, bullets in jobs:
        draw_card(d, (80, y, 1840, y + 218), outline=col, width=3)
        d.rectangle([82, y + 2, 98, y + 216], fill=col)
        d.text((130, y + 22), f"[PASS]  {title}", font=F_H2, fill=col)
        by = y + 72
        for b in bullets:
            d.text((146, by), f"- {b}", font=F_BODY, fill=TEXT)
            by += 34
        y += 242
    return img


def slide_12_tradeoffs_closing() -> Image.Image:
    img, d = new_canvas("06 / ENGINEERING HONESTY & NEXT STEPS", "Documented Trade-Offs & Explore AtlasStore on GitHub", "Real systems engineering means measuring bottlenecks and stating boundaries clearly.", 12, 12)

    tradeoffs = [
        ("Durability vs. Throughput", AMBER,
         "fsync() per write (ALWAYS) drops throughput from 12,538 ops/s (BATCH) to 246 ops/s due to physical flush latency."),
        ("Lock Contention & Amdahl's Law", RED,
         "Single-thread hot RAM workload reaches 1.20M ops/s, dropping to 194k ops/s at 8 threads due to coarse-grained shared_mutex + 20% writes. Sharded partitions & RCU snapshots are the documented next step."),
        ("Quorum Consistency != Linearizability", PURPLE,
         "N=3, W=2, R=2 with LWW timestamps provides tunable eventual consistency—not linearizability—under clock skew or partial write failures."),
    ]
    y = 232
    for title, col, body in tradeoffs:
        draw_card(d, (80, y, 1840, y + 162), outline=col, width=2)
        d.text((120, y + 22), title, font=F_H2, fill=col)
        draw_wrapped(d, 120, y + 68, body, F_BODY, TEXT, 1680, line_gap=8)
        y += 180

    # Closing GitHub banner
    draw_card(d, (80, 800, 1840, 950), fill=(18, 38, 64), outline=GREEN, width=3)
    d.text((120, 824), "Explore the Code, 10 Mermaid Architecture Diagrams & Reproducible Benchmarks", font=F_H2, fill=GREEN)
    d.text((120, 882), "https://github.com/Pranavee-GP/AtlasStore   |   make -j all test bench", font=F_MONO_B, fill=ACCENT)
    return img


SLIDE_BUILDERS = [
    # Segment 1 (Hook & Problem)
    (0, 0.50, slide_01_problem_hook),
    (0, 0.50, slide_02_problem_to_solution),
    # Segment 2 (What AtlasStore Is)
    (1, 0.52, slide_03_layered_arch),
    (1, 0.48, slide_04_data_structures),
    # Segment 3 (LSM Writes & Compaction)
    (2, 0.54, slide_05_wal_write_path),
    (2, 0.46, slide_06_sstable_compaction),
    # Segment 4 (Reads & Benchmarks)
    (3, 0.46, slide_07_read_path),
    (3, 0.54, slide_08_benchmarks),
    # Segment 5 (Concurrency & Distributed)
    (4, 0.52, slide_09_consistent_hash_cluster),
    (4, 0.48, slide_10_failover_cli),
    # Segment 6 (Rigor & Closing)
    (5, 0.48, slide_11_ci_sanitizers),
    (5, 0.52, slide_12_tradeoffs_closing),
]


def build_video(audio_path: Path, timings_path: Path, video_path: Path) -> None:
    if not audio_path.exists() or not timings_path.exists():
        print("[INFO] Generating voiceover and exact segment timings first...")
        asyncio.run(gv.build_voiceover(audio_path, timings_path))

    timing_data = json.loads(timings_path.read_text(encoding="utf-8"))
    segments = timing_data["segments"]
    total_audio_dur = float(timing_data["total_duration"])

    # Compute per-slide display durations aligned to each voiceover segment
    xfade_d = 0.40
    slide_durations: list[float] = []
    for seg_idx, weight, _ in SLIDE_BUILDERS:
        seg_dur = float(segments[seg_idx]["duration"])
        slide_durations.append(seg_dur * weight)

    # Adjust durations so sum(d) - (N-1)*xfade_d == total_audio_dur exactly
    raw_total = sum(slide_durations)
    target_sum = total_audio_dur + (len(slide_durations) - 1) * xfade_d
    scale = target_sum / raw_total
    slide_durations = [d * scale for d in slide_durations]

    video_path.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="atlas_vid_") as tmp:
        tmp_dir = Path(tmp)
        slide_paths: list[Path] = []
        for idx, (_, _, builder) in enumerate(SLIDE_BUILDERS):
            out_png = tmp_dir / f"slide_{idx + 1:02d}.png"
            print(f"[SLIDE] Rendering {out_png.name} ({slide_durations[idx]:.2f}s)...")
            img = builder()
            img.save(out_png, format="PNG")
            slide_paths.append(out_png)

        # Build FFmpeg command with smooth xfade transitions between all 12 slides
        cmd = ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error"]
        for p, dur in zip(slide_paths, slide_durations):
            cmd += ["-loop", "1", "-t", f"{dur:.3f}", "-i", str(p)]
        cmd += ["-i", str(audio_path)]

        audio_input_idx = len(slide_paths)
        filters: list[str] = []
        for i in range(len(slide_paths)):
            filters.append(f"[{i}:v]fps=30,format=yuv420p,setsar=1[v{i}]")

        transitions = [
            "fade", "smoothleft", "fade", "smoothleft", "fade", "smoothleft",
            "fade", "smoothleft", "fade", "smoothleft", "fade",
        ]
        prev = "[v0]"
        offset = slide_durations[0] - xfade_d
        for i in range(1, len(slide_paths)):
            out_v = f"[xf{i}]"
            tr = transitions[(i - 1) % len(transitions)]
            filters.append(
                f"{prev}[v{i}]xfade=transition={tr}:duration={xfade_d:.2f}:offset={offset:.3f}{out_v}"
            )
            prev = out_v
            offset += slide_durations[i] - xfade_d

        filter_complex = ";".join(filters)
        cmd += [
            "-filter_complex", filter_complex,
            "-map", prev,
            "-map", f"{audio_input_idx}:a",
            "-c:v", "libx264",
            "-preset", "medium",
            "-tune", "stillimage",
            "-crf", "22",
            "-pix_fmt", "yuv420p",
            "-c:a", "aac",
            "-b:a", "160k",
            "-movflags", "+faststart",
            "-shortest",
            str(video_path),
        ]

        print("[ENCODE] Rendering 1920x1080 H.264 MP4 with synchronized modulated audio...")
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"FFmpeg video encode failed: {res.stderr}")

    size_mb = video_path.stat().st_size / (1024.0 * 1024.0)
    dur_out = gv.probe_duration(video_path)
    print(f"[OK] Wrote {video_path} ({size_mb:.2f} MiB, {dur_out:.2f}s, 1920x1080 @ 30fps)")


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    media_dir = root / "docs" / "media"
    audio_path = media_dir / "atlasstore_voiceover.mp3"
    timings_path = media_dir / "voiceover_timings.json"
    video_path = media_dir / "atlasstore_walkthrough.mp4"
    build_video(audio_path, timings_path, video_path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
