# PhantomOS Technical Architecture Reference

This document details the low-level engineering design of **PhantomOS**: toolchain and Buildroot configuration, Linux kernel optimizations, PID 1 stateless OverlayFS mounting, SysVinit boot sequencing, ZRAM and RAM Disk allocation, modular SquashFS addons, and custom C/GTK2 desktop components.

---

## 1. Build System & Base Platform

PhantomOS is compiled from source using **Buildroot 2024.02.1** (`configs/phantomos_defconfig`):

| Component | Configuration / Value | Notes |
| :--- | :--- | :--- |
| Architecture | `x86_64` (`BR2_x86_64=y`) | Configured for QEMU/KVM and standard x86_64 hardware |
| C Library / Toolchain | Bootlin external x86_64 glibc (`BR2_TOOLCHAIN_EXTERNAL_BOOTLIN_X86_64_GLIBC_STABLE=y`) | Full glibc compatibility for third-party binaries & AppImages |
| Device Management | Dynamic `eudev` (`BR2_ROOTFS_DEVICE_CREATION_DYNAMIC_EUDEV=y`) | Handles `/dev` nodes, VirtIO devices, and input hotplug |
| Hostname / Timezone | `phantomos` / `Asia/Ho_Chi_Minh` | Configured via `BR2_TARGET_GENERIC_HOSTNAME` and `TZ_INFO` |
| Root Filesystem Targets | `rootfs.squashfs` (zstd) + `rootfs.ext4` (`600M`) | SquashFS for `--stateless` default; ext4 for `--rw` dev mode |
| Post-Build Hook | `scripts/post-build.sh` | Cross-compiles custom C/GTK2 apps, installs Wi-Fi firmware cache, populates `/home/phantom`, removes boot-time heavy daemons |
| Post-Image Hook | `overlayfs/build-initramfs.sh` | Packages `overlayfs/init` into `initramfs.cpio.gz` |

### Default Accounts & Permissions
Defined in `configs/users-table.txt` and `configs/permissions.txt`:
- `root` (password `root`, SHA-512)
- `phantom` (UID `1000`, password `phantom`, `sudo` group enabled via `rootfs-overlay/etc/sudoers`)

---

## 2. Linux Kernel Configuration (`configs/linux-fragment.config`)

Applied on top of `BR2_LINUX_KERNEL_USE_ARCH_DEFAULT_CONFIG`:
- **Initramfs & Early Boot:** `CONFIG_BLK_DEV_INITRD=y`, `CONFIG_RD_GZIP=y`, `CONFIG_RD_ZSTD=y`, `CONFIG_DEVTMPFS_MOUNT=y`.
- **Stateless Filesystems:** `CONFIG_OVERLAY_FS=y`, `CONFIG_SQUASHFS=y` with `CONFIG_SQUASHFS_DECOMP_MULTI_PERCPU=y`, `CONFIG_SQUASHFS_XZ=y`, `CONFIG_SQUASHFS_ZSTD=y`, `CONFIG_TMPFS_POSIX_ACL=y`, `CONFIG_TMPFS_XATTR=y`, `CONFIG_EXT4_FS=y`.
- **Built-in VirtIO Drivers (Sub-second Boot):** `CONFIG_KVM_GUEST=y`, `CONFIG_VIRTIO_PCI=y`, `CONFIG_VIRTIO_BLK=y`, `CONFIG_VIRTIO_NET=y`, `CONFIG_VIRTIO_CONSOLE=y`, `CONFIG_VIRTIO_BALLOON=y`, `CONFIG_VIRTIO_INPUT=y`, `CONFIG_HW_RANDOM_VIRTIO=y`.
- **Desktop Display & Audio:** `CONFIG_DRM_VIRTIO_GPU=y`, `CONFIG_DRM_FBDEV_EMULATION=y`, `CONFIG_USB_XHCI_HCD=y`, `CONFIG_SND_HDA_INTEL=y`, `CONFIG_SND_INTEL8X0=y`.
- **Memory Compression & Isolation:** `CONFIG_SWAP=y`, `CONFIG_ZSMALLOC=y`, `CONFIG_CRYPTO_ZSTD=y`, `CONFIG_ZRAM=y`, `CONFIG_ZRAM_DEF_COMP_ZSTD=y`, `CONFIG_TRANSPARENT_HUGEPAGE=y`, `CONFIG_CGROUPS=y`, `CONFIG_NAMESPACES=y`, `CONFIG_USER_NS=y`, `CONFIG_SECCOMP=y`.
- **Modular Wi-Fi (`=m`):** Intel (`iwlwifi`/`iwlmvm`), Realtek (`rtw88`/`rtw89`/`rtl8xxxu`), Atheros (`ath9k`/`ath10k`), MediaTek (`mt7921e`) compiled as loadable modules with `CONFIG_FW_LOADER_COMPRESS_ZSTD=y` so zero RAM is consumed when unused.

---

## 3. Stateless PID 1 Mount Flow (`overlayfs/init`)

When booted with default `--stateless` flags (`root=/dev/vda rootfstype=squashfs`):

```mermaid
sequenceDiagram
    participant Kernel as Linux Kernel
    participant Init as overlayfs/init (PID 1)
    participant Lower as /dev/vda (rootfs.squashfs RO)
    participant RAM as tmpfs (50% RAM)
    participant Merged as /newroot (OverlayFS)
    participant SysV as /sbin/init (BusyBox)

    Kernel->>Init: Mount initramfs & execute /init
    Init->>Init: Mount /proc, /sys, /dev & parse /proc/cmdline
    Init->>Lower: Wait up to 5s (50ms poll) & mount RO -> /mnt/lower
    Init->>RAM: Mount tmpfs (size=50%) -> /mnt/upper/{upper,work}
    Init->>Merged: Mount overlay (lowerdir, upperdir, workdir)
    Init->>Merged: Move /mnt/lower & /mnt/upper -> /newroot/mnt/.overlay/{lower,upper}
    Init->>Merged: Move /proc, /sys, /dev
    Init->>SysV: exec switch_root /newroot /sbin/init
```

### Kernel Command-Line Flags
| Parameter | Default | Purpose |
| :--- | :--- | :--- |
| `root=` | `/dev/vda` | Block device containing SquashFS (or ext4 in `--rw` mode) |
| `rootfstype=` | `squashfs` | Root filesystem type |
| `phantom.overlay_size=` | `50%` | Maximum RAM allocation for OverlayFS `upperdir` `tmpfs` |
| `headless` | *(unset)* | Instructs `S40xorg` and `S90desktop` to skip GUI startup |
| `quiet` | *(set by default)* | Suppresses verbose early initramfs logs |
| `phantom.debug` | *(unset)* | Enables `set -x` tracing in `overlayfs/init` |

Both layers remain inspectable at runtime under `/mnt/.overlay/lower` (SquashFS RO) and `/mnt/.overlay/upper` (ephemeral `tmpfs` RW).

---

## 4. SysVinit Sequence & Memory Architecture

BusyBox `/sbin/init` executes `/etc/init.d/S*` in numeric order:

| Script | Scope | Behavior |
| :--- | :--- | :--- |
| `S15zram` | All modes | Creates `/dev/zram0` sized to `100%` `MemTotal` with `zstd` compression, sets `vm.swappiness=180`, `vm.page-cluster=0`, `vm.watermark_scale_factor=125` |
| `S16tuning` | All modes | Applies `/etc/sysctl.conf` and raises file descriptor limit (`ulimit -n 65536`) |
| `S35wifi` | If Wi-Fi HW present | Configures wireless interface / `wpa_supplicant` |
| `S40xorg` | Desktop only | Starts `Xorg :0` (skipped when `headless` is in `/proc/cmdline`) |
| `S45browser` | Desktop only | Scans `/dev/vdb`..`/dev/vdd`, mounts `browser.squashfs` read-only at `/opt/firefox` |
| `S46backend` | All modes | Scans `/dev/vdb`..`/dev/vdd`, verifies `/opt/backend/jre/bin/java`, mounts `backend.squashfs` read-only at `/opt/backend` |
| `S50ramdisk` | All modes | Mounts `tmpfs` (`noatime,nodiratime`) at `/var/lib/data` (`512M`, `1777`) and `/var/log/backend` (`256M`, `1777`); links `/var/lib/redis -> /var/lib/data/redis` |
| `S50redis` | All modes | Starts `redis-server` listening on `127.0.0.1:6379` |
| `S55audio` | Desktop only | Initializes Intel HDA mixer levels |
| `S90desktop` | Desktop only | Launches `/usr/bin/phantom-login` on `DISPLAY=:0` (skipped in `headless` mode) |

> **On-Demand Heavy Servers:** `scripts/post-build.sh` removes `S50postgresql`, `S50nginx`, and `S50apache` during rootfs construction so they never consume boot time or idle RAM unless started explicitly via `phantom-pg` or manual service scripts.

---

## 5. Modular Image Footprint (`output/images/`)

Measured output artifact sizes from Buildroot + addon packagers (`zstd` SquashFS):

| Artifact | Builder Script | Size | Mount / Role |
| :--- | :--- | :--- | :--- |
| `bzImage` | `scripts/build-os.sh` | `~13 MB` | Linux kernel x86_64 |
| `initramfs.cpio.gz` | `overlayfs/build-initramfs.sh` | `~1.3 MB` | Early userspace PID 1 OverlayFS init |
| `rootfs.squashfs` | `scripts/build-os.sh` | `~121 MB` | Base OS, Xorg, Fluxbox, C/GTK2 apps, Arch QA CLI packages |
| `browser.squashfs` | `scripts/fetch-browser.sh` | `~104 MB` | Firefox ESR (`/opt/firefox`) |
| `backend.squashfs` | `scripts/fetch-backend.sh` | `~822 MB` | `jlink` JRE, sample backend JAR, JMeter, Postman, Bruno, mitmproxy, DBeaver CE, DB Browser, Wireshark, k6, vegeta, hyperfine, xh |
| `rootfs.ext4` | `scripts/build-os.sh` | `600 MB` (sparse ext4) | Writable rootfs for `--rw` / `--dev` debugging |

---

## 6. Custom C/GTK2 & Benchmarking Applications (`apps/`)

Cross-compiled against staging `gtk+-2.0`, `xrandr`, `libinput`, `libudev`, `X11`, and `libcrypt` inside `scripts/post-build.sh`:

| Binary | Libraries | Role |
| :--- | :--- | :--- |
| `phantom-login` | GTK2, X11, `libcrypt` | Graphical display manager authenticating local PAM/shadow accounts before starting Fluxbox |
| `phantom-panel` | GTK2, X11, XRandR | Lightweight top bar with clock, system status, session power controls (Reboot/Shutdown) |
| `phantom-dock` | GTK2, X11 | Bottom application launcher dock |
| `phantom-overview` | GTK2, X11 | Workspace/application overview launcher |
| `phantom-monitor` | GTK2 | Real-time CPU, RAM, OverlayFS, and per-process resource viewer |
| `phantom-settings` | GTK2, X11, XRandR | Display resolution and basic system settings utility |
| `phantom-gestures` | `libinput`, `libudev`, X11 | Touchpad/gesture event handler |
| `phantom-bench` | `pthreads` | Native multi-threaded C HTTP load-testing tool built directly into `/usr/bin/phantom-bench` |
