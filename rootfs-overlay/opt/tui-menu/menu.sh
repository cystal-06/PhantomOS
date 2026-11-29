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
                --backtitle "PhantomOS Backend Tester v2.0  |  Backend: ${STATUS_TXT}" \
                --title " BACKEND LAB & TEST CONSOLE " \
                --menu "Dung phim mui ten va Enter de chon:" 20 68 10 \
                1 "Khoi dong / Restart Backend API (:8080)" \
                2 "Dung Backend API" \
                3 "Test nhanh API & Stress Test (phantom-bench)" \
                4 "Chay Apache JMeter Stress Test (Non-GUI CLI)" \
                5 "Mo Apache JMeter GUI (Neu dang o Desktop)" \
                6 "Xem Log Backend realtime (/var/log/backend)" \
                7 "Kiem tra RAM Disk (/var/lib/data), Java JRE & Port" \
                8 "Giam sat tai nguyen he thong (htop)" \
                9 "Thong tin IP & Cau hinh mang" \
                10 "Khoi dong lai he thong (Reset sach Stateless)" \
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
            5)
                if [ -n "${DISPLAY:-}" ] && [ -x /opt/backend/jmeter/bin/jmeter ]; then
                    nohup jmeter >/dev/null 2>&1 &
                    echo "[+] Da mo JMeter GUI."
                else
                    echo "[-] Can moi truong X11 Desktop va backend.squashfs."
                fi
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            6)
                phantom-backend logs
                echo ""
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            7)
                echo "=== Java Runtime (jlink) ==="
                java -version 2>&1 || true
                echo ""
                echo "=== RAM Disk (tmpfs) ==="
                df -h /var/lib/data /var/log/backend 2>/dev/null || df -h /var/lib/data
                echo ""
                echo "=== ZRAM ==="
                cat /proc/swaps 2>/dev/null || true
                echo ""
                echo "=== Processes ==="
                ps | grep -E 'java|Backend|jmeter' | grep -v grep || echo "Khong co process Java nao dang chay."
                echo ""
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            8)
                htop
                ;;
            9)
                ip addr show
                echo ""
                echo "Sysctl somaxconn: $(cat /proc/sys/net/core/somaxconn 2>/dev/null || echo N/A)"
                read -p "Nhan Enter de quay lai menu..." _
                ;;
            10)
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
