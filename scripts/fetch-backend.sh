#!/bin/bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILDROOT_DIR="${DIR}/buildroot-2024.02.1"
DL_DIR="${BUILDROOT_DIR}/dl/backend"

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

OUT_SQUASHFS="${BUILDROOT_DIR}/output/images/backend.squashfs"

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

REFRESH_FLAG="${1:-}"
fetch_cached "${JMETER_TGZ}" "Apache JMeter ${JMETER_VER}" "${JMETER_URLS[@]}"
fetch_cached "${POSTMAN_TGZ}" "Postman (Linux x64)" "${POSTMAN_URL}"
fetch_cached "${K6_TGZ}" "Grafana k6 ${K6_VER}" "${K6_URL}"
fetch_cached "${XH_TGZ}" "xh ${XH_VER} API CLI" "${XH_URL}"

STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "${STAGE_DIR}"' EXIT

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

echo "[+] Installing k6 (${K6_VER}) & xh (${XH_VER})..."
mkdir -p "${STAGE_DIR}/bin" "${STAGE_DIR}/app" "${STAGE_DIR}/plans"
tar -xzf "${K6_TGZ}" -C "${STAGE_DIR}" "k6-${K6_VER}-linux-amd64/k6"
mv "${STAGE_DIR}/k6-${K6_VER}-linux-amd64/k6" "${STAGE_DIR}/bin/k6"
rmdir "${STAGE_DIR}/k6-${K6_VER}-linux-amd64"

tar -xzf "${XH_TGZ}" -C "${STAGE_DIR}" "xh-${XH_VER}-x86_64-unknown-linux-musl/xh"
mv "${STAGE_DIR}/xh-${XH_VER}-x86_64-unknown-linux-musl/xh" "${STAGE_DIR}/bin/xh"
rmdir "${STAGE_DIR}/xh-${XH_VER}-x86_64-unknown-linux-musl"

echo "[+] Compiling sample backend service (backend-sample.jar)..."
BUILD_CLS="${STAGE_DIR}/classes"
mkdir -p "${BUILD_CLS}"
"${JAVAC_BIN}" -d "${BUILD_CLS}" "${DIR}/backend-sample/src/PhantomBackendServer.java"
"${JAR_BIN}" --create --file "${STAGE_DIR}/app/backend-sample.jar" \
    --main-class PhantomBackendServer -C "${BUILD_CLS}" .
rm -rf "${BUILD_CLS}"
cp "${DIR}/backend-sample/backend-stress.jmx" "${STAGE_DIR}/plans/backend-stress.jmx"
cp "${DIR}/backend-sample/k6-stress.js" "${STAGE_DIR}/plans/k6-stress.js"

echo "[+] Packing ${OUT_SQUASHFS} (zstd)..."
chmod 0755 "${STAGE_DIR}"
chmod -R a+rX "${STAGE_DIR}"
"${MKSQUASHFS}" "${STAGE_DIR}" "${OUT_SQUASHFS}.tmp" \
    -comp zstd -Xcompression-level 19 -all-root -noappend >/dev/null
mv "${OUT_SQUASHFS}.tmp" "${OUT_SQUASHFS}"

echo "[+] Ready: ${OUT_SQUASHFS} ($(du -h "${OUT_SQUASHFS}" | cut -f1))"
ls -lh "${OUT_SQUASHFS}"
