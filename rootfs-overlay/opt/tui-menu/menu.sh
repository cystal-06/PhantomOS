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
                --backtitle "PhantomOS Backend Tester v2.1  |  Backend: ${STATUS_TXT}" \
                --title " BACKEND LAB & TEST CONSOLE " \
                --menu "Dung phim mui ten va Enter de chon:" 25 70 15 \
                1 "Khoi dong / Restart Backend API (:8080)" \
                2 "Dung Backend API" \
                3 "Test nhanh API & Stress Test (phantom-bench)" \
                4 "Chay Grafana k6 Stress Test (CLI)" \
                5 "Chay Apache JMeter Stress Test (Non-GUI CLI)" \
                6 "Mo Apache JMeter GUI (Desktop)" \
                7 "Mo Postman (Desktop)" \
                8 "Mo DB Browser for SQLite GUI (Desktop)" \
                9 "Mo Wireshark Packet Sniffer GUI (Desktop)" \
                10 "Mo Redis CLI (127.0.0.1:6379)" \
                11 "Bat goi tin HTTP :8080 (tcpdump CLI)" \
                12 "Xem Log Backend realtime (/var/log/backend)" \
                13 "Kiem tra RAM Disk, SQLite, Redis, JRE & Tools" \
                14 "Giam sat tai nguyen he thong (htop)" \
                15 "Thong tin IP & Cau hinh mang" \
                16 "Khoi dong lai he thong (Reset sach Stateless)" \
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
                echo "=== Kiem tra /api/health ==="
                curl -s http://127.0.0.1:8080/api/health || echo "Backend chua chay!"
                echo ""
                echo "=== Stress Test: 2000 requests / 25 threads ==="
                if command -v phantom-bench >/dev/null 2>&1; then
                    phantom-bench -c 25 -n 2000 http://127.0.0.1:8080/api/items
                else
                    echo "phantom-bench khong kha dung."
                fi
                echo ""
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
                if [ -n "${DISPLAY:-}" ] && [ -x /opt/backend/postman/app/postman ]; then
                    nohup postman >/dev/null 2>&1 &
                    echo "[+] Da mo Postman."
                else
                    echo "[-] Can moi truong X11 Desktop va backend.squashfs."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            8)
                if [ -n "${DISPLAY:-}" ] && [ -x /opt/backend/sqlitebrowser/usr/bin/sqlitebrowser ]; then
                    nohup sqlitebrowser >/dev/null 2>&1 &
                    echo "[+] Da mo DB Browser for SQLite (/var/lib/data/phantom.db)."
                else
                    echo "[-] Can moi truong X11 Desktop va backend.squashfs."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            9)
                if [ -n "${DISPLAY:-}" ] && [ -x /opt/backend/wireshark/AppRun ]; then
                    nohup wireshark >/dev/null 2>&1 &
                    echo "[+] Da mo Wireshark GUI."
                else
                    echo "[-] Can moi truong X11 Desktop va backend.squashfs."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            10)
                if command -v redis-cli >/dev/null 2>&1; then
                    echo "[+] Ket noi Redis 127.0.0.1:6379 (go 'exit' de thoat)..."
                    redis-cli ping || true
                    redis-cli
                else
                    echo "[-] Chua cai dat redis-cli."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            11)
                if command -v tcpdump >/dev/null 2>&1; then
                    echo "[+] Dang bat goi tin tren loopback/eth0 port 8080 (Nhan Ctrl+C de dung)..."
                    sudo -n tcpdump -i any -nn -A port 8080 2>/dev/null || tcpdump -i any -nn -A port 8080 || true
                else
                    echo "[-] Chua cai dat tcpdump."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            12)
                phantom-backend logs
                echo ""
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            13)
                echo "=== Java Runtime (jlink) ==="
                java -version 2>&1 || true
                echo ""
                echo "=== Installed API, DB & Network Tools ==="
                command -v k6 xh jq curl jmeter postman sqlitebrowser wireshark sqlite3 redis-server redis-cli tcpdump phantom-bench 2>/dev/null || true
                echo ""
                echo "=== SQLite & Redis Status ==="
                ls -lh /var/lib/data/phantom.db 2>/dev/null || echo "Chua co phantom.db (khoi dong Backend API de tao)."
                redis-cli ping 2>/dev/null || echo "Redis: not running"
                echo ""
                echo "=== RAM Disk (tmpfs) ==="
                df -h /var/lib/data /var/log/backend 2>/dev/null || df -h /var/lib/data
                echo ""
                echo "=== ZRAM ==="
                cat /proc/swaps 2>/dev/null || true
                echo ""
                echo "=== Processes ==="
                ps | grep -E 'java|Backend|jmeter|postman|k6|redis|sqlitebrowser|wireshark' | grep -v grep || echo "Khong co process nao dang chay."
                echo ""
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            14)
                htop
                ;;
            15)
                ip addr show
                echo ""
                echo "Sysctl somaxconn: $(cat /proc/sys/net/core/somaxconn 2>/dev/null || echo N/A)"
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            16)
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
