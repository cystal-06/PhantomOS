# PhantomOS User & Backend QA Testing Guide

This guide covers building PhantomOS, booting QEMU/KVM profiles, deploying backend applications, managing in-memory databases, and using the integrated Arch-style QA, API, benchmark, and network debugging toolchain.

---

## 1. Building & Updating Images

### Initial Build (Full OS + Addon Modules)
```bash
# 1. Build kernel, initramfs, and rootfs images
./scripts/build-os.sh

# 2. Package optional Firefox ESR addon (browser.squashfs)
./scripts/fetch-browser.sh

# 3. Package Backend JRE, sample API & GUI/CLI QA tools (backend.squashfs)
./scripts/fetch-backend.sh
```

> **Note:** `scripts/fetch-backend.sh` requires a host JDK (`java`, `javac`, `jar`, `jlink`) and `curl`. Downloaded archives are cached in `buildroot-2024.02.1/dl/backend` (or `/tmp/phantom-backend-dl` if `< 2.5 GB` free space). Pass `--refresh` to force re-downloading upstream tools.

### Fast Incremental Rebuilds
- **Changed `rootfs-overlay/`, `/etc/init.d/`, `apps/`, or `overlayfs/`:**
  ```bash
  ./scripts/update-rootfs.sh
  ```
- **Changed only `backend-sample/src/PhantomBackendServer.java` or backend tool versions:**
  ```bash
  ./scripts/fetch-backend.sh
  ```

---

## 2. Running PhantomOS on QEMU/KVM

`scripts/run-qemu.sh` attaches KVM acceleration automatically when `/dev/kvm` is accessible and forwards host port `8080` -> VM port `8080`.

| Command | Mode | Hardware / Display Defaults |
| :--- | :--- | :--- |
| `./scripts/run-qemu.sh` (or `--desktop`) | Stateless Desktop | `2048M` RAM, up to 4 vCPUs, `1920x1080` VirtIO GPU, `browser.squashfs` + `backend.squashfs` |
| `./scripts/run-qemu.sh --headless` | Stateless CLI | Serial console (`-nographic`), skips Xorg/Fluxbox (~1.3–1.5s boot) |
| `./scripts/run-qemu.sh --no-browser` | Desktop (no Firefox) | Skips `browser.squashfs` |
| `./scripts/run-qemu.sh --no-backend` | Desktop (minimal) | Skips `backend.squashfs` |
| `./scripts/run-qemu.sh --rw` | Writable Ext4 | Boots `rootfs.ext4` read-write for persistent kernel/rootfs development |
| `./scripts/run-qemu.sh --mem 4096M --cpus 4 --debug` | Custom resources | Overrides RAM/vCPUs and prints verbose `overlayfs/init` trace |

### Default Credentials
- **Standard user (`sudo`):** `phantom` / `phantom`
- **Root:** `root` / `root`

---

## 3. Running Backend Services & Spring Boot Apps

### Built-In Sample Service (`:8080`)
`backend.squashfs` compiles `backend-sample/src/PhantomBackendServer.java` with SQLite JDBC (`3.47.1.0`) and Redis connectivity:

```bash
phantom-backend start     # Starts JRE (:8080) with -Xms64m -Xmx384m
phantom-backend status    # Checks PID and queries /api/health
phantom-backend logs      # Tails /var/log/backend/backend.log
phantom-backend restart
phantom-backend stop
```

Available built-in endpoints (`http://127.0.0.1:8080` inside VM or on host via port forwarding):
- `GET /` — Built-in web dashboard
- `GET /api/health` — Service & runtime health status (JSON)
- `GET / POST /api/items` — CRUD stored in SQLite WAL on RAM Disk (`/var/lib/data/phantom.db`)
- `GET / POST /api/cache` — Read/write benchmark via Redis (`127.0.0.1:6379`)
- `GET /api/compute` — CPU-bound test endpoint

### Deploying Your Own Spring Boot / Java JAR
`phantom-backend` searches JAR paths in priority order:
1. `/var/lib/data/app.jar` (RAM Disk — easiest for live testing)
2. `/opt/backend/app/custom.jar`
3. `/opt/backend/app/backend-sample.jar` (fallback)

To run your own JAR (a starter project is in `backend-sample/spring-boot/`):
```bash
cp your-service.jar /var/lib/data/app.jar
phantom-backend restart
```
Set `PHANTOM_BACKEND_PORT=<port>` to override port `8080`.

---

## 4. Databases & RAM Disk (`/var/lib/data`)

All database files reside inside the `512M` `tmpfs` mount at `/var/lib/data` for RAM-speed I/O:

| Engine | Connection / Management | Notes |
| :--- | :--- | :--- |
| **SQLite 3** | `/var/lib/data/phantom.db` (`sqlite3`) | WAL mode + JSON1 + metadata enabled |
| **Redis** | `127.0.0.1:6379` (`redis-cli`) | Started automatically at boot (`S50redis`), persisted temporarily in `/var/lib/data/redis` |
| **PostgreSQL** | `postgresql://postgres@127.0.0.1:5432/phantom` | Managed on-demand via `phantom-pg` wrapper (`initdb --auth=trust` inside `/var/lib/data/pgdata`) |
| **DBeaver CE** | `dbeaver` / Desktop icon | Universal GUI SQL client |
| **DB Browser for SQLite** | `sqlitebrowser` (`v3.13.1`) / Desktop icon | Graphical SQLite schema/data inspector |

### `phantom-pg` Quick Commands
```bash
phantom-pg start    # Initializes /var/lib/data/pgdata if empty & creates DB 'phantom'
phantom-pg status   # Checks pg_isready on 127.0.0.1:5432
phantom-pg psql     # Starts DB if needed and opens psql shell
phantom-pg bench    # Runs pgbench (-c 10 -T 5) on RAM Disk
phantom-pg stop
```

---

## 5. Integrated QA, Stress Test & Debug Toolchain

### Unified Control Consoles
- **Backend Lab TUI:** Run `/opt/tui-menu/menu.sh` (or click the **Backend Lab** Desktop icon) for an interactive `dialog` menu controlling Backend `:8080`, `k6`, `JMeter`, `Postman`/`Bruno`, `mitmweb`, `PostgreSQL`, `Redis`, `Wireshark`/`tcpdump`, `nmap`, `stress-ng`/`fio`, and stateless reboot.
- **Multi-pane Tmux Workspace:** Run `phantom-tmux-lab` (or click **Tmux Lab**) to open a pre-configured `tmux` session with Zsh, `htop`, and service status pane.

### Tool Reference by Category

| Category | CLI Commands & GUI Apps | Typical Usage |
| :--- | :--- | :--- |
| **HTTP Load & Stress** | `k6` (`v0.54.0`), `jmeter` (`5.6.3`), `vegeta` (`v12.13.0`), `ab`, `phantom-bench` | `k6 run /opt/backend/plans/k6-stress.js`<br>`jmeter -n -t /opt/backend/plans/backend-stress.jmx -l /var/log/backend/jmeter.jtl`<br>`echo "GET http://127.0.0.1:8080/api/health" \| vegeta attack -rate=500 -duration=3s \| vegeta report`<br>`ab -l -n 1000 -c 20 http://127.0.0.1:8080/api/health` |
| **CLI / System Bench** | `hyperfine` (`v2.0.0`), `stress-ng`, `fio`, `iperf3`, `httping` | `hyperfine 'curl -s http://127.0.0.1:8080/api/health'`<br>`fio` on `/var/lib/data` vs disk |
| **API & HTTP Proxy** | `postman`, `bruno` (`4.4.0`), `mitmproxy`/`mitmdump`/`mitmweb` (`12.3.1`), `phantom-mitmweb-gui`, `xh` (`v0.23.1`), `curl`, `jq` | `phantom-mitmweb-gui` starts Proxy on `:8082` and Web UI on `http://127.0.0.1:8081`<br>`xh http://127.0.0.1:8080/api/items` |
| **Network & Packets** | `wireshark` (`4.6.9`), `tcpdump`, `nmap`/`ncat`/`nping`, `nc` (`netcat-openbsd`), `socat`, `mtr`, `dig`/`nslookup`, `iftop` | `sudo tcpdump -i lo port 8080 -w /var/log/backend/cap.pcap`<br>`nmap -sT -p 8080,6379,5432 127.0.0.1` |
| **Kernel / Process Debug** | `strace`, `lsof`, `mpstat`, `iostat`, `pidstat`, `sar`, `iotop`, `ncdu`, `htop`, `phantom-monitor` | `sudo lsof -i :8080`<br>`sudo strace -f -p $(cat /tmp/.phantom-backend.pid)` |
| **Proxy / LB & Shell** | `nginx`, `haproxy`, `bash`, `zsh`, `tmux`, `git`, `ssh`/`scp` | Test reverse-proxy & upstream balancing in front of `:8080` |

### Desktop Shortcuts (`/etc/skel/Desktop/`)
In Desktop mode, Fluxbox + Desktop provides direct icons for:
`backend.desktop`, `browser.desktop`, `bruno.desktop`, `dbeaver.desktop`, `editor.desktop`, `filemanager.desktop`, `jmeter.desktop`, `mitmweb.desktop`, `monitor.desktop`, `net-monitor.desktop`, `postgresql.desktop`, `postman.desktop`, `settings.desktop`, `sqlitebrowser.desktop`, `terminal.desktop`, `tmux-lab.desktop`, `wireshark.desktop`.

---

## 6. Stateless Verification Suite

Run the automated PTY/QEMU test harness from the host to confirm OverlayFS immutability across reboot, user `phantom` / `root` authentication, `sudo` privilege escalation, RAM Disk mount health, and headless boot isolation:

```bash
./scripts/test-stateless.sh
```

Expected final output: `[test] ALL STATELESS & AUTH CHECKS PASSED!`
