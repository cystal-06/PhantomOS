# PhantomOS

> A minimal, stateless Linux micro-distribution built on Buildroot and OverlayFS, engineered for isolated, reproducible backend performance, API, database, and network testing.

[![Buildroot](https://img.shields.io/badge/Buildroot-2024.02.1-blue.svg)](https://buildroot.org/)
[![Toolchain](https://img.shields.io/badge/Toolchain-Bootlin%20x86__64%20glibc-informational.svg)]()
[![Architecture](https://img.shields.io/badge/Architecture-Stateless%20OverlayFS-green.svg)](docs/ARCHITECTURE.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

---

## Overview

**PhantomOS** compiles a streamlined Linux kernel (`x86_64`) and minimal BusyBox/glibc root filesystem using **Buildroot 2024.02.1**, combined with a modular SquashFS addon layout (`browser.squashfs`, `backend.squashfs`). Every runtime modification executes inside ephemeral RAM (`tmpfs` upper layer + ZRAM compressed swap + RAM Disks), guaranteeing clean state across reboots and eliminating configuration drift between test runs.

It boots in two profiles from the same root filesystem:
- **Headless CLI Profile (`headless`)**: Skips Xorg/Fluxbox (~1.3–1.5s boot, ~40 MB idle RAM) for automated CI/stress-test pipelines.
- **Desktop GUI Profile (`desktop`)**: Boots X.Org + Fluxbox (`PhantomDark` theme) + custom C/GTK2 desktop suite (`phantom-login`, `phantom-panel`, `phantom-dock`, `phantom-overview`, `phantom-monitor`, `phantom-settings`, `phantom-gestures`) and full GUI QA tools.

---

## Key Capabilities

- **Stateless OverlayFS Root**: Read-only zstd-compressed `rootfs.squashfs` mounted as lowerdir, paired with volatile `tmpfs` (`50%` physical RAM by default) via custom PID 1 `overlayfs/init`.
- **In-Memory Databases & Logging (RAM Disk)**: `S50ramdisk` mounts `/var/lib/data` (`512M` `tmpfs`) and `/var/log/backend` (`256M` `tmpfs`) for disk-bottleneck-free SQLite, PostgreSQL, Redis, and benchmark logging.
- **Arch-Style ZRAM + Kernel Tuning**: `S15zram` configures `/dev/zram0` at `100%` physical RAM using `zstd` (`vm.swappiness=180`), while `S16tuning` applies `sysctl.conf` and raises `ulimit -n 65536`.
- **Modular Addon Images**: Keeps base OS lightweight (`rootfs.squashfs` ~121 MB) while mounting optional read-only addons on demand:
  - `browser.squashfs` (~104 MB) -> `/opt/firefox` (Firefox ESR)
  - `backend.squashfs` (~822 MB) -> `/opt/backend` (trimmed OpenJDK JRE via `jlink`, JMeter `5.6.3`, Postman, Bruno `4.4.0`, mitmproxy/mitmweb `12.3.1`, DBeaver CE, DB Browser for SQLite `v3.13.1`, Wireshark `4.6.9`, Grafana `k6 v0.54.0`, `vegeta v12.13.0`, `xh v0.23.1`, `hyperfine v2.0.0`)
- **Full Arch-Equivalent QA CLI Stack**: Built directly into rootfs via Buildroot — `nmap`/`ncat`/`nping`, `httping`, ApacheBench (`ab`), `stress-ng`, `fio`, `iperf3`, `netcat-openbsd`, `socat`, `mtr`, `bind-tools` (`dig`, `nslookup`), `iftop`, `strace`, `lsof`, `sysstat`, `iotop`, `ncdu`, `postgresql`, `redis`, `sqlite3`, `nginx`, `haproxy`, `zsh`, `tmux`, `git`, and `openssh`.

---

## Architecture Summary

```mermaid
flowchart TD
    Boot["QEMU / x86_64 Boot (bzImage + initramfs.cpio.gz)"] --> InitPID1["overlayfs/init (PID 1)"]
    InitPID1 --> Lower["/mnt/.overlay/lower: rootfs.squashfs (RO zstd)"]
    InitPID1 --> Upper["/mnt/.overlay/upper: tmpfs (RW 50% RAM)"]
    Lower & Upper --> Merged["OverlayFS Union Mount -> switch_root /sbin/init"]
    Merged --> SysInit["BusyBox /etc/init.d/S*"]
    SysInit --> Mem["S15zram (zstd swap) + S16tuning + S50ramdisk (/var/lib/data, /var/log/backend)"]
    SysInit --> Addons["S45browser (/opt/firefox) + S46backend (/opt/backend)"]
    SysInit --> Profile{"headless in /proc/cmdline?"}
    Profile -- Yes --> CLI["Headless Shell + S50redis + Backend Lab"]
    Profile -- No --> Desktop["S40xorg + S90desktop (phantom-login -> Fluxbox PhantomDark)"]
```

For deep internals, boot sequence details, memory layouts, and Buildroot/kernel configuration specs, see **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)**.

---

## Documentation

| Document | Description |
| :--- | :--- |
| **[Architecture & Technical Reference](docs/ARCHITECTURE.md)** | Kernel config, `overlayfs/init` PID 1 flow, SysVinit boot scripts, ZRAM/RAM Disk tuning, SquashFS addon design, custom C/GTK2 apps |
| **[User & QA Testing Guide](docs/USER_GUIDE.md)** | Host prerequisites, build pipeline, QEMU options, Backend/Spring Boot deployment, SQLite/Redis/PostgreSQL, Backend Lab TUI, API/Stress/Network tools |
| **[Contributing Guidelines](CONTRIBUTING.md)** | Gitflow branching model, DCO commit standards, and pre-merge verification checklist |
| **[Backend Sample Guide](backend-sample/README.md)** | Built-in `PhantomBackendServer.java` (:8080) endpoints & custom Spring Boot JAR instructions |

---

## Repository Layout

```text
PhantomOS/
├── apps/                 # Custom C/GTK2/X11 apps (phantom-login, phantom-panel, phantom-dock,
│                         # phantom-overview, phantom-monitor, phantom-settings, phantom-gestures, phantom-bench)
├── backend-sample/       # Sample Java SQLite+Redis backend (:8080), Spring Boot template, JMeter/k6 plans
├── configs/              # phantomos_defconfig, linux-fragment.config, users-table.txt, permissions.txt
├── docs/                 # Technical architecture & user documentation
├── overlayfs/            # Custom initramfs PID 1 mount script (init) & packager (build-initramfs.sh)
├── patches/              # Buildroot host compatibility patches
├── rootfs-overlay/       # Target filesystem overlay (/etc/init.d/S*, /usr/bin/* wrappers, Fluxbox, Backend Lab TUI)
└── scripts/              # build-os.sh, fetch-backend.sh, fetch-browser.sh, update-rootfs.sh, run-qemu.sh, test-stateless.sh
```

---

## Quick Start

### 1. Host Prerequisites
* **Arch Linux:** `sudo pacman -S --needed base-devel git bc rsync ncurses qemu-system-x86 jdk-openjdk curl python`
* **Ubuntu / Debian:** `sudo apt install build-essential git bc rsync libncurses-dev qemu-system-x86 default-jdk curl python3 squashfs-tools`

### 2. Build Base OS & Optional Addon Modules
```bash
# Build kernel, initramfs, and rootfs (rootfs.squashfs + rootfs.ext4)
./scripts/build-os.sh

# Build optional Firefox ESR module -> browser.squashfs
./scripts/fetch-browser.sh

# Build Backend Runtime + QA Tools module -> backend.squashfs
./scripts/fetch-backend.sh
```

### 3. Boot & Verify in QEMU
```bash
# Full Desktop GUI (1920x1080 VirtIO GPU + Fluxbox + Desktop QA tools)
./scripts/run-qemu.sh --desktop

# Headless CLI profile (~1.3-1.5s boot, ~40MB idle RAM)
./scripts/run-qemu.sh --headless

# Automated stateless OverlayFS, auth & sudo verification suite
./scripts/test-stateless.sh
```

* **Standard User (`sudo`):** `phantom` / password `phantom`
* **Administrator:** `root` / password `root`
* **Host Port Forwarding:** Host `localhost:8080` forwards to VM `:8080`

---

## License

This project is open-source under the [MIT License](LICENSE).
