#!/bin/sh
# ========================================================
# PhantomOS Backend Tester Console (TUI)
# ========================================================

show_menu() {
    while true; do
        STATUS_TXT="STOPPED"
        if phantom-backend status 2>/dev/null | grep -q "Running"; then
            STATUS_TXT="RUNNING (:8080)"
        fi

        CHOICE=$(dialog --clear \
                --backtitle "PhantomOS Arch QA Lab v3.0  |  Backend: ${STATUS_TXT}" \
                --title " BACKEND LAB & ARCH QA SUITE " \
                --menu "Dung phim mui ten va Enter de chon:" 28 74 18 \
                1 "Khoi dong / Restart Backend API (:8080)" \
                2 "Dung Backend API" \
                3 "Load Benchmark (phantom-bench / k6 / vegeta / ab)" \
                4 "Chay Grafana k6 Stress Test (CLI)" \
                5 "Chay Apache JMeter Stress Test (Non-GUI CLI)" \
                6 "Mo Apache JMeter GUI (Desktop)" \
                7 "Mo Postman / Bruno (Desktop API GUI)" \
                8 "Mo mitmweb Proxy GUI (:8082 -> Web :8081)" \
                9 "Mo DB Browser (SQLite) / DBeaver CE (Universal DB)" \
                10 "PostgreSQL RAM DB (:5432 Start / psql / pgbench)" \
                11 "Redis CLI (127.0.0.1:6379)" \
                12 "Mo Wireshark GUI / Chay tcpdump :8080" \
                13 "Network Tools (nmap localhost, iftop, ss/lsof)" \
                14 "System Benchmark (stress-ng, fio RAM Disk, sysstat)" \
                15 "Mo Arch Tmux Lab (tmux + zsh + htop)" \
                16 "Kiem tra toan bo Tools, RAM Disk & Logs" \
                17 "Khoi dong lai he thong (Reset sach Stateless)" \
                0 "Thoat ra Shell Terminal" \
                2>&1 >/dev/tty)

        clear
        case "$CHOICE" in
            1)
                phantom-backend restart
                echo ""
                echo "Health check:"
                curl -s http://127.0.0.1:8080/api/health 2>/dev/null || true
                echo ""
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            2)
                phantom-backend stop
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            3)
                echo "=== 1. phantom-bench (2000 reqs / 25 threads) ==="
                command -v phantom-bench >/dev/null 2>&1 && phantom-bench -c 25 -n 2000 http://127.0.0.1:8080/api/items || true
                echo ""
                echo "=== 2. ApacheBench ab (1000 reqs / 20 conc) ==="
                command -v ab >/dev/null 2>&1 && ab -l -n 1000 -c 20 http://127.0.0.1:8080/api/health || true
                echo ""
                echo "=== 3. Vegeta (500 req/s trong 3s) ==="
                if command -v vegeta >/dev/null 2>&1; then
                    echo "GET http://127.0.0.1:8080/api/health" | vegeta attack -rate=500 -duration=3s | vegeta report
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            4)
                K6_PLAN="/opt/backend/plans/k6-stress.js"
                if [ -f "${K6_PLAN}" ] && command -v k6 >/dev/null 2>&1; then
                    k6 run "${K6_PLAN}"
                else
                    echo "[-] Chua mount backend.squashfs (/opt/backend/bin/k6)."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            5)
                PLAN="/opt/backend/plans/backend-stress.jmx"
                OUT_JTL="/var/log/backend/jmeter-result.jtl"
                rm -f "${OUT_JTL}"
                if [ -f "${PLAN}" ] && [ -x /opt/backend/jmeter/bin/jmeter ]; then
                    echo "[+] Dang chay JMeter non-GUI stress test..."
                    jmeter -n -t "${PLAN}" -l "${OUT_JTL}"
                    echo "[+] Ket qua da luu tai ${OUT_JTL}"
                else
                    echo "[-] Chua mount backend.squashfs (/opt/backend/jmeter)."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            6)
                if [ -n "${DISPLAY:-}" ] && [ -x /opt/backend/jmeter/bin/jmeter ]; then
                    nohup jmeter >/dev/null 2>&1 &
                    echo "[+] Da mo JMeter GUI."
                else
                    echo "[-] Can moi truong X11 Desktop va backend.squashfs."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            7)
                if [ -n "${DISPLAY:-}" ]; then
                    printf "Chon [1] Postman  hoac  [2] Bruno: "
                    read -r api_pick
                    case "${api_pick}" in
                        2) [ -x /opt/backend/bruno/bruno ] && nohup bruno >/dev/null 2>&1 & echo "[+] Da mo Bruno." ;;
                        *) [ -x /opt/backend/postman/app/postman ] && nohup postman >/dev/null 2>&1 & echo "[+] Da mo Postman." ;;
                    esac
                else
                    echo "[-] Can moi truong X11 Desktop."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            8)
                if [ -n "${DISPLAY:-}" ] && [ -x /opt/backend/mitmproxy/mitmweb ]; then
                    nohup phantom-mitmweb-gui >/dev/null 2>&1 &
                    echo "[+] Da mo mitmweb (Proxy :8082 | Web UI http://127.0.0.1:8081)."
                else
                    echo "[-] Can moi truong X11 Desktop va backend.squashfs."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            9)
                if [ -n "${DISPLAY:-}" ]; then
                    printf "Chon [1] DB Browser (SQLite)  hoac  [2] DBeaver CE: "
                    read -r db_pick
                    case "${db_pick}" in
                        2) [ -x /opt/backend/dbeaver/dbeaver ] && nohup dbeaver >/dev/null 2>&1 & echo "[+] Da mo DBeaver CE." ;;
                        *) [ -x /opt/backend/sqlitebrowser/usr/bin/sqlitebrowser ] && nohup sqlitebrowser >/dev/null 2>&1 & echo "[+] Da mo DB Browser." ;;
                    esac
                else
                    echo "[-] Can moi truong X11 Desktop."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            10)
                printf "Chon [1] Start PostgreSQL  [2] Open psql  [3] Chay pgbench: "
                read -r pg_pick
                case "${pg_pick}" in
                    2) phantom-pg psql ;;
                    3) phantom-pg bench ;;
                    *) phantom-pg start ;;
                esac
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            11)
                if command -v redis-cli >/dev/null 2>&1; then
                    echo "[+] Ket noi Redis 127.0.0.1:6379 (go 'exit' de thoat)..."
                    redis-cli ping || true
                    redis-cli
                else
                    echo "[-] Chua cai dat redis-cli."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            12)
                printf "Chon [1] Wireshark GUI  [2] tcpdump port 8080 CLI: "
                read -r net_pick
                case "${net_pick}" in
                    2)
                        echo "[+] Bat goi tin port 8080 (Ctrl+C de dung)..."
                        sudo -n tcpdump -i any -nn -A port 8080 2>/dev/null || tcpdump -i any -nn -A port 8080 || true
                        ;;
                    *)
                        [ -n "${DISPLAY:-}" ] && nohup wireshark >/dev/null 2>&1 & echo "[+] Da mo Wireshark GUI."
                        ;;
                esac
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            13)
                echo "=== Nmap Port Scan (127.0.0.1) ==="
                nmap -sT -p 80,443,5432,6379,8080,8081,8082 127.0.0.1 2>/dev/null || true
                echo ""
                echo "=== Listening Sockets (lsof) ==="
                lsof -i -P -n 2>/dev/null | head -n 20 || true
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            14)
                echo "=== fio RAM Disk Benchmark (/var/lib/data) ==="
                if command -v fio >/dev/null 2>&1; then
                    fio --name=ramdisk_randrw --directory=/var/lib/data --size=64M --bs=4k --rw=randrw --numjobs=2 --runtime=3 --time_based --group_reporting --unlink=1 || true
                fi
                echo ""
                echo "=== stress-ng CPU Quick Test (2s) ==="
                command -v stress-ng >/dev/null 2>&1 && stress-ng --cpu 2 --timeout 2s --metrics-brief || true
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            15)
                phantom-tmux-lab
                ;;
            16)
                echo "=== Arch QA Tools Inventory ==="
                for cmd in k6 vegeta ab hyperfine xh jq curl jmeter postman bruno sqlitebrowser dbeaver mitmweb wireshark tcpdump nmap ncat nping nc socat mtr dig iftop iperf3 httping strace lsof mpstat iotop ncdu stress-ng fio sqlite3 redis-cli psql nginx haproxy bash zsh tmux git ssh; do
                    if command -v "$cmd" >/dev/null 2>&1; then
                        printf "  [OK] %-14s" "$cmd"
                    else
                        printf "  [--] %-14s" "$cmd"
                    fi
                done
                echo ""
                echo ""
                echo "=== Services & RAM Disk ==="
                phantom-backend status || true
                phantom-pg status || true
                redis-cli ping 2>/dev/null || true
                df -h /var/lib/data /var/log/backend 2>/dev/null || true
                echo ""
                phantom-backend logs
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            17)
                sudo -n /sbin/reboot || reboot
                ;;
            0|"")
                break
                ;;
        esac
    done
}

if command -v dialog >/dev/null 2>&1; then
    show_menu
else
    echo "He thong chua cai dat dialog. Vui long su dung CLI thong thuong."
fi
