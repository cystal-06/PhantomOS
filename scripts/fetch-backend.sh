#!/bin/bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILDROOT_DIR="${DIR}/buildroot-2024.02.1"
OUT_SQUASHFS="${BUILDROOT_DIR}/output/images/backend.squashfs"

AVAIL_MB="$(df -Pm "${BUILDROOT_DIR}" | awk 'NR==2 {print $4}')"
if [ "${AVAIL_MB:-0}" -lt 2500 ]; then
    DL_DIR="/tmp/phantom-backend-dl"
else
    DL_DIR="${BUILDROOT_DIR}/dl/backend"
fi

JMETER_VER="5.6.3"
JMETER_TGZ="${DL_DIR}/apache-jmeter-${JMETER_VER}.tgz"
JMETER_URLS=(
    "https://dlcdn.apache.org/jmeter/binaries/apache-jmeter-${JMETER_VER}.tgz"
    "https://downloads.apache.org/jmeter/binaries/apache-jmeter-${JMETER_VER}.tgz"
    "https://archive.apache.org/dist/jmeter/binaries/apache-jmeter-${JMETER_VER}.tgz"
)

POSTMAN_TGZ="${DL_DIR}/postman-linux-x64.tar.gz"
POSTMAN_URL="https://dl.pstmn.io/download/latest/linux_64"

K6_VER="v0.54.0"
K6_TGZ="${DL_DIR}/k6-${K6_VER}-linux-amd64.tar.gz"
K6_URL="https://github.com/grafana/k6/releases/download/${K6_VER}/k6-${K6_VER}-linux-amd64.tar.gz"

XH_VER="v0.23.1"
XH_TGZ="${DL_DIR}/xh-${XH_VER}-x86_64-unknown-linux-musl.tar.gz"
XH_URL="https://github.com/ducaale/xh/releases/download/${XH_VER}/xh-${XH_VER}-x86_64-unknown-linux-musl.tar.gz"

VEGETA_VER="v12.13.0"
VEGETA_TGZ="${DL_DIR}/vegeta_${VEGETA_VER#v}_linux_amd64.tar.gz"
VEGETA_URL="https://github.com/tsenart/vegeta/releases/download/${VEGETA_VER}/vegeta_${VEGETA_VER#v}_linux_amd64.tar.gz"

HYPERFINE_VER="v2.0.0"
HYPERFINE_TGZ="${DL_DIR}/hyperfine-${HYPERFINE_VER}-x86_64-unknown-linux-musl.tar.gz"
HYPERFINE_URL="https://github.com/sharkdp/hyperfine/releases/download/${HYPERFINE_VER}/hyperfine-${HYPERFINE_VER}-x86_64-unknown-linux-musl.tar.gz"

MITMPROXY_VER="12.3.1"
MITMPROXY_TGZ="${DL_DIR}/mitmproxy-${MITMPROXY_VER}-linux-x86_64.tar.gz"
MITMPROXY_URL="https://downloads.mitmproxy.org/${MITMPROXY_VER}/mitmproxy-${MITMPROXY_VER}-linux-x86_64.tar.gz"

BRUNO_VER="4.4.0"
BRUNO_APPIMAGE="${DL_DIR}/bruno_${BRUNO_VER}_x86_64_linux.AppImage"
BRUNO_URL="https://github.com/usebruno/bruno/releases/download/v${BRUNO_VER}/bruno_${BRUNO_VER}_x86_64_linux.AppImage"

DBEAVER_TGZ="${DL_DIR}/dbeaver-ce-latest-linux.gtk.x86_64.tar.gz"
DBEAVER_URL="https://dbeaver.io/files/dbeaver-ce-latest-linux.gtk.x86_64.tar.gz"

SQLITEBROWSER_VER="v3.13.1"
SQLITEBROWSER_APPIMAGE="${DL_DIR}/DB.Browser.for.SQLite-${SQLITEBROWSER_VER}-x86.64-v2.AppImage"
SQLITEBROWSER_URL="https://github.com/sqlitebrowser/sqlitebrowser/releases/download/${SQLITEBROWSER_VER}/DB.Browser.for.SQLite-${SQLITEBROWSER_VER}-x86.64-v2.AppImage"

WIRESHARK_VER="4.6.9"
WIRESHARK_APPIMAGE="${DL_DIR}/Wireshark-${WIRESHARK_VER}.glibc2.34-1_JB-x86_64.AppImage"
WIRESHARK_URL="https://github.com/ryuuzaki42/Wireshark_AppImage/releases/download/${WIRESHARK_VER}/Wireshark-${WIRESHARK_VER}.glibc2.34-1_JB-x86_64.AppImage"

SQLITE_JDBC_VER="3.47.1.0"
SLF4J_VER="2.0.16"
SQLITE_JDBC_JAR="${DL_DIR}/sqlite-jdbc-${SQLITE_JDBC_VER}.jar"
SLF4J_API_JAR="${DL_DIR}/slf4j-api-${SLF4J_VER}.jar"
SLF4J_NOP_JAR="${DL_DIR}/slf4j-nop-${SLF4J_VER}.jar"

MKSQUASHFS="$(command -v mksquashfs || true)"
if [ -x "${BUILDROOT_DIR}/output/host/bin/mksquashfs" ]; then
    MKSQUASHFS="${BUILDROOT_DIR}/output/host/bin/mksquashfs"
fi
if [ -z "${MKSQUASHFS}" ]; then
    echo "[-] mksquashfs not found. Build OS first or install squashfs-tools." >&2
    exit 1
fi

JAVA_BIN="$(command -v java || true)"
JAVAC_BIN="$(command -v javac || true)"
JAR_BIN="$(command -v jar || true)"
JLINK_BIN="$(command -v jlink || true)"
if [ -n "${JAVA_HOME:-}" ] && [ -x "${JAVA_HOME}/bin/jlink" ]; then
    JLINK_BIN="${JAVA_HOME}/bin/jlink"
fi
if [ -z "${JLINK_BIN}" ] && [ -x "/usr/lib/jvm/default/bin/jlink" ]; then
    JLINK_BIN="/usr/lib/jvm/default/bin/jlink"
fi
if [ -z "${JAVA_BIN}" ] || [ -z "${JAVAC_BIN}" ] || [ -z "${JAR_BIN}" ] || [ -z "${JLINK_BIN}" ]; then
    echo "[-] Host JDK (java, javac, jar, jlink) is required to build backend.squashfs." >&2
    exit 1
fi

mkdir -p "${DL_DIR}" "$(dirname "${OUT_SQUASHFS}")"

fetch_cached() {
    local dest="$1" label="$2"
    shift 2
    if [ ! -f "${dest}" ] || [ "${REFRESH_FLAG:-}" = "--refresh" ]; then
        echo "[+] Downloading ${label}..."
        local ok=0
        for url in "$@"; do
            echo "    -> ${url}"
            if curl -4 -fSL --connect-timeout 15 "${url}" -o "${dest}.tmp"; then
                mv "${dest}.tmp" "${dest}"
                ok=1
                break
            fi
            rm -f "${dest}.tmp"
        done
        if [ "${ok}" -ne 1 ]; then
            echo "[-] Failed to download ${label}." >&2
            exit 1
        fi
    else
        echo "[+] Using cached ${label}: ${dest}"
    fi
}

extract_appimage() {
    local img="$1" dest_dir="$2" label="$3"
    local work_dir
    work_dir="$(mktemp -d /tmp/phantom-appimg.XXXXXX)"
    echo "[+] Extracting ${label}..."
    chmod +x "${img}"
    (cd "${work_dir}" && "${img}" --appimage-extract >/dev/null)
    rm -rf "${dest_dir}"
    mv "${work_dir}/squashfs-root" "${dest_dir}"
    rm -rf "${work_dir}"
}

REFRESH_FLAG="${1:-}"
fetch_cached "${JMETER_TGZ}" "Apache JMeter ${JMETER_VER}" "${JMETER_URLS[@]}"
fetch_cached "${POSTMAN_TGZ}" "Postman (Linux x64)" "${POSTMAN_URL}"
fetch_cached "${K6_TGZ}" "Grafana k6 ${K6_VER}" "${K6_URL}"
fetch_cached "${XH_TGZ}" "xh ${XH_VER} API CLI" "${XH_URL}"
fetch_cached "${VEGETA_TGZ}" "Vegeta ${VEGETA_VER}" "${VEGETA_URL}"
fetch_cached "${HYPERFINE_TGZ}" "hyperfine ${HYPERFINE_VER}" "${HYPERFINE_URL}"
fetch_cached "${MITMPROXY_TGZ}" "mitmproxy ${MITMPROXY_VER}" "${MITMPROXY_URL}"
fetch_cached "${BRUNO_APPIMAGE}" "Bruno ${BRUNO_VER}" "${BRUNO_URL}"
fetch_cached "${DBEAVER_TGZ}" "DBeaver CE (Linux x64)" "${DBEAVER_URL}"
fetch_cached "${SQLITEBROWSER_APPIMAGE}" "DB Browser for SQLite ${SQLITEBROWSER_VER}" "${SQLITEBROWSER_URL}"
fetch_cached "${WIRESHARK_APPIMAGE}" "Wireshark ${WIRESHARK_VER}" "${WIRESHARK_URL}"
fetch_cached "${SQLITE_JDBC_JAR}" "SQLite JDBC ${SQLITE_JDBC_VER}" \
    "https://repo1.maven.org/maven2/org/xerial/sqlite-jdbc/${SQLITE_JDBC_VER}/sqlite-jdbc-${SQLITE_JDBC_VER}.jar"
fetch_cached "${SLF4J_API_JAR}" "SLF4J API ${SLF4J_VER}" \
    "https://repo1.maven.org/maven2/org/slf4j/slf4j-api/${SLF4J_VER}/slf4j-api-${SLF4J_VER}.jar"
fetch_cached "${SLF4J_NOP_JAR}" "SLF4J NOP ${SLF4J_VER}" \
    "https://repo1.maven.org/maven2/org/slf4j/slf4j-nop/${SLF4J_VER}/slf4j-nop-${SLF4J_VER}.jar"

STAGE_DIR="$(mktemp -d /tmp/phantom-backend-stage.XXXXXX)"
TMP_SQUASHFS="/tmp/backend.squashfs.tmp.$$"
trap 'rm -rf "${STAGE_DIR}" "${TMP_SQUASHFS}"' EXIT

echo "[+] Generating trimmed JRE via jlink..."
JLINK_MODULES="java.base,java.compiler,java.datatransfer,java.desktop,java.instrument,java.logging,java.management,java.naming,java.net.http,java.prefs,java.rmi,java.scripting,java.security.jgss,java.security.sasl,java.sql,java.sql.rowset,java.xml,jdk.charsets,jdk.crypto.ec,jdk.httpserver,jdk.unsupported"
"${JLINK_BIN}" \
    --add-modules "${JLINK_MODULES}" \
    --strip-debug \
    --no-header-files \
    --no-man-pages \
    --compress=zip-6 \
    --output "${STAGE_DIR}/jre"

echo "[+] Extracting and trimming Apache JMeter ${JMETER_VER}..."
tar -xzf "${JMETER_TGZ}" -C "${STAGE_DIR}"
mv "${STAGE_DIR}/apache-jmeter-${JMETER_VER}" "${STAGE_DIR}/jmeter"
rm -rf \
    "${STAGE_DIR}/jmeter/docs" \
    "${STAGE_DIR}/jmeter/printable_docs" \
    "${STAGE_DIR}/jmeter/bin/examples" \
    "${STAGE_DIR}/jmeter/bin/"*.cmd \
    "${STAGE_DIR}/jmeter/bin/"*.bat

echo "[+] Extracting Official Postman (Linux x64)..."
tar -xzf "${POSTMAN_TGZ}" -C "${STAGE_DIR}"
mv "${STAGE_DIR}/Postman" "${STAGE_DIR}/postman"

extract_appimage "${SQLITEBROWSER_APPIMAGE}" "${STAGE_DIR}/sqlitebrowser" "DB Browser for SQLite ${SQLITEBROWSER_VER}"
extract_appimage "${WIRESHARK_APPIMAGE}" "${STAGE_DIR}/wireshark" "Wireshark ${WIRESHARK_VER}"
extract_appimage "${BRUNO_APPIMAGE}" "${STAGE_DIR}/bruno" "Bruno ${BRUNO_VER}"
rm -rf "${STAGE_DIR}/wireshark/usr/share/doc" "${STAGE_DIR}/sqlitebrowser/usr/share/doc" "${STAGE_DIR}/bruno/usr/share/doc"

echo "[+] Extracting DBeaver CE & mitmproxy ${MITMPROXY_VER}..."
tar -xzf "${DBEAVER_TGZ}" -C "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}/mitmproxy"
tar -xzf "${MITMPROXY_TGZ}" -C "${STAGE_DIR}/mitmproxy"

echo "[+] Installing k6 (${K6_VER}), xh (${XH_VER}), vegeta (${VEGETA_VER}), hyperfine (${HYPERFINE_VER})..."
mkdir -p "${STAGE_DIR}/bin" "${STAGE_DIR}/app/lib" "${STAGE_DIR}/plans"
tar -xzf "${K6_TGZ}" -C "${STAGE_DIR}" "k6-${K6_VER}-linux-amd64/k6"
mv "${STAGE_DIR}/k6-${K6_VER}-linux-amd64/k6" "${STAGE_DIR}/bin/k6"
rmdir "${STAGE_DIR}/k6-${K6_VER}-linux-amd64"

tar -xzf "${XH_TGZ}" -C "${STAGE_DIR}" "xh-${XH_VER}-x86_64-unknown-linux-musl/xh"
mv "${STAGE_DIR}/xh-${XH_VER}-x86_64-unknown-linux-musl/xh" "${STAGE_DIR}/bin/xh"
rmdir "${STAGE_DIR}/xh-${XH_VER}-x86_64-unknown-linux-musl"

tar -xzf "${VEGETA_TGZ}" -C "${STAGE_DIR}/bin" vegeta
tar -xzf "${HYPERFINE_TGZ}" -C "${STAGE_DIR}/bin" --strip-components=1 "hyperfine-${HYPERFINE_VER}-x86_64-unknown-linux-musl/hyperfine"

echo "[+] Compiling sample backend service (SQLite + Redis backed)..."
cp "${SQLITE_JDBC_JAR}" "${STAGE_DIR}/app/lib/"
cp "${SLF4J_API_JAR}" "${STAGE_DIR}/app/lib/"
cp "${SLF4J_NOP_JAR}" "${STAGE_DIR}/app/lib/"

BUILD_CLS="${STAGE_DIR}/classes"
mkdir -p "${BUILD_CLS}"
"${JAVAC_BIN}" -cp "${STAGE_DIR}/app/lib/*" -d "${BUILD_CLS}" "${DIR}/backend-sample/src/PhantomBackendServer.java"
cat > "${STAGE_DIR}/MANIFEST.MF" <<EOF
Manifest-Version: 1.0
Main-Class: PhantomBackendServer
Class-Path: lib/sqlite-jdbc-${SQLITE_JDBC_VER}.jar lib/slf4j-api-${SLF4J_VER}.jar lib/slf4j-nop-${SLF4J_VER}.jar
EOF
"${JAR_BIN}" --create --file "${STAGE_DIR}/app/backend-sample.jar" \
    --manifest="${STAGE_DIR}/MANIFEST.MF" -C "${BUILD_CLS}" .
rm -rf "${BUILD_CLS}" "${STAGE_DIR}/MANIFEST.MF"
cp "${DIR}/backend-sample/backend-stress.jmx" "${STAGE_DIR}/plans/backend-stress.jmx"
cp "${DIR}/backend-sample/k6-stress.js" "${STAGE_DIR}/plans/k6-stress.js"

echo "[+] Packing ${OUT_SQUASHFS} (zstd)..."
chmod 0755 "${STAGE_DIR}"
chmod -R a+rX "${STAGE_DIR}"
"${MKSQUASHFS}" "${STAGE_DIR}" "${TMP_SQUASHFS}" \
    -comp zstd -Xcompression-level 19 -all-root -noappend >/dev/null
rm -f "${OUT_SQUASHFS}"
mv "${TMP_SQUASHFS}" "${OUT_SQUASHFS}"

echo "[+] Ready: ${OUT_SQUASHFS} ($(du -h "${OUT_SQUASHFS}" | cut -f1))"
ls -lh "${OUT_SQUASHFS}"
