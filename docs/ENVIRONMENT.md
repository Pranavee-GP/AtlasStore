# Development Environment Inspection Report

**Project:** AtlasStore — Distributed Storage & Query Engine  
**Inspection Date:** 2026-12-26  
**Project Root (Windows):** `C:\Users\SRIKANTH\.gemini\antigravity\scratch\AtlasStore`  
**Project Root (WSL2):** `/mnt/c/Users/SRIKANTH/.gemini/antigravity/scratch/AtlasStore`

---

## 1. Host System (Windows)

| Component | Observed Value | Notes |
| --- | --- | --- |
| Operating System | Microsoft Windows 11 Home Single Language (10.0.26300, 64-bit) | Host OS |
| Disk Space (`C:`) | 73.21 GB free / 163.98 GB used | Sufficient for source, builds, and test data |
| Disk Space (`D:`) | 878.84 GB free / 52.66 GB used | Ample secondary storage |
| Windows `g++` | MinGW.org GCC 6.3.0 (`C:\MinGW\bin\g++.exe`) | Too old for C++20; not used |
| Windows `clang++` / `cl` | Not found | — |
| Windows `cmake` | Not found | — |
| Windows `git` | `git version 2.56.1.windows.2` | Installed |
| Windows `docker` | Not found | Container configs provided for Docker hosts / CI |
| Windows `gh` (GitHub CLI) | Not found | Not authenticated |
| Windows `python` | Python 3.10.11 | Available for helper scripts/docs |
| Windows `ffmpeg` | FFmpeg 9.1 (gyan.dev essentials build) | Available for technical video production |
| Windows `obs64` | Not found | Screen capture can use FFmpeg `gdigrab` or OBS if installed later |

---

## 2. Target Build & Execution Environment (WSL2 — Ubuntu 24.04.5 LTS)

WSL2 with Ubuntu 24.04.5 LTS is installed and selected as the primary build, test, and benchmark environment because it provides a modern C++20 compiler, POSIX sockets (`sys/socket.h`), POSIX durability primitives (`fsync`, `fdatasync`, `fork`), and GCC sanitizer runtimes.

| Component | Observed Value | Status |
| --- | --- | --- |
| Distribution | Ubuntu 24.04.5 LTS (WSL2) | Ready |
| Linux Kernel | `6.18.58.1-microsoft-standard-WSL2` (`x86_64`) | Ready |
| CPU Cores | 8 vCPUs | Ready |
| Memory / Swap | 3.7 GiB RAM (3.2 GiB available) / 1.0 GiB Swap | Sufficient |
| Root Filesystem (`/`) | 1007 GiB total / 954 GiB available (1% used) | Ready |
| `g++` / `gcc` | GCC 13.3.0 (`Ubuntu 13.3.0-6ubuntu2~24.04.1`) | Full C++20 support |
| `clang++` | Not installed | GCC 13.3.0 covers C++20 + ASan/UBSan/TSan |
| `make` | GNU Make 4.3 | Installed — used for zero-install local builds |
| `cmake` | Not installed in WSL2 | `CMakeLists.txt` is maintained and validated via Docker/CI; `Makefile` provides an equivalent local build without requiring root privileges |
| `ninja` | Not installed | Not required |
| `git` | `git version 2.43.0` | Installed |
| `python3` | Python 3.12.3 | Installed |
| `docker` | Not installed in WSL2 | `Dockerfile` and `docker-compose.yml` provided for container hosts and CI |
| `gh` | Not installed | Standard `git` push workflow supported |
| `valgrind` / `gdb` | Not installed | ASan + UBSan + TSan provide faster runtime checking |

---

## 3. Sanitizer Compatibility Verification

Verified on Ubuntu 24.04.5 LTS with `g++ 13.3.0`:

| Sanitizer | Result | Notes |
| --- | --- | --- |
| AddressSanitizer + UBSan (`-fsanitize=address,undefined`) | **Passed** | Runs natively without special flags |
| ThreadSanitizer (`-fsanitize=thread`) | **Passed with `setarch x86_64 -R`** | On Linux kernel 6.18+ with high ASLR entropy (`mmap_rnd_bits`), GCC 13 TSan aborts with `FATAL: ThreadSanitizer: unexpected memory mapping` unless ASLR is disabled for the test binary using `setarch $(uname -m) -R <binary>`. This requires no root privileges and is built into `make test-tsan`. |

---

## 4. Missing Dependencies & Lightweight Alternatives

1. **CMake (not installed locally in WSL2, `sudo` requires interactive password):**
   - **Action taken:** Provide both a complete `CMakeLists.txt` (for standard CMake environments, IDEs, Docker, and GitHub Actions CI) and a synchronized `Makefile` (using the pre-installed GNU Make 4.3 + GCC 13.3.0) so all binaries, tests, sanitizers, and benchmarks build and run immediately with zero extra installations.
   - **To install later:** `sudo apt-get update && sudo apt-get install -y cmake`
2. **Docker (not installed on host or WSL2):**
   - **Action taken:** Provide a multi-stage `Dockerfile` and a 3-node `docker-compose.yml`, while running live 3-node distributed integration tests natively as separate local TCP processes/instances inside WSL2.
   - **To install later:** Install Docker Desktop with WSL2 integration enabled or Docker Engine inside WSL2.
3. **GitHub CLI (`gh`) and OBS Studio:**
   - **Action taken:** Repository is initialized with standard `git` and GitHub Actions workflow (`.github/workflows/ci.yml`). FFmpeg 9.1 is available on Windows for lightweight command-line screen/terminal video assembly if needed.
4. **Heavyweight C++ test frameworks (GoogleTest / Boost):**
   - **Action taken:** Zero external third-party C++ library dependencies. AtlasStore uses only the C++20 Standard Library and POSIX system APIs, paired with a compact, deterministic self-contained test harness (`tests/test_framework.hpp`) compatible with CTest and `make test`.

---

## 5. Existing Files Check

Inspected `C:\Users\SRIKANTH\.gemini\antigravity\scratch` prior to creation: 8 unrelated project folders exist (`durga-shadow-puppet-short`, `finguard-eval`, `Indian-Mythology-Puppet-Studio`, `pranavee-resume`, `quantum-ai-channel`, `rama-vanavasam-styles`, `rama-vanavasam-telugu-anime`, `youtube-3d-studio`). None were modified; AtlasStore is isolated in its own directory `AtlasStore/`.
