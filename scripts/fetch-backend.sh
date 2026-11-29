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
if [ ! -f "${JMETER_TGZ}" ] || [ "${1:-}" = "--refresh" ]; then
    echo "[+] Downloading Apache JMeter ${JMETER_VER}..."
    dl_ok=0
    for url in "${JMETER_URLS[@]}"; do
        echo "    -> ${url}"
        if curl -4 -fSL --connect-timeout 15 "${url}" -o "${JMETER_TGZ}.tmp"; then
            mv "${JMETER_TGZ}.tmp" "${JMETER_TGZ}"
            dl_ok=1
            break
        fi
        rm -f "${JMETER_TGZ}.tmp"
    done
    if [ "${dl_ok}" -ne 1 ]; then
        echo "[-] Failed to download Apache JMeter ${JMETER_VER}." >&2
        exit 1
    fi
else
    echo "[+] Using cached JMeter archive: ${JMETER_TGZ}"
fi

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

echo "[+] Compiling sample backend service (backend-sample.jar)..."
BUILD_CLS="${STAGE_DIR}/classes"
mkdir -p "${BUILD_CLS}" "${STAGE_DIR}/app" "${STAGE_DIR}/plans"
"${JAVAC_BIN}" -d "${BUILD_CLS}" "${DIR}/backend-sample/src/PhantomBackendServer.java"
"${JAR_BIN}" --create --file "${STAGE_DIR}/app/backend-sample.jar" \
    --main-class PhantomBackendServer -C "${BUILD_CLS}" .
rm -rf "${BUILD_CLS}"
cp "${DIR}/backend-sample/backend-stress.jmx" "${STAGE_DIR}/plans/backend-stress.jmx"

echo "[+] Packing ${OUT_SQUASHFS} (zstd)..."
chmod 0755 "${STAGE_DIR}"
chmod -R a+rX "${STAGE_DIR}"
"${MKSQUASHFS}" "${STAGE_DIR}" "${OUT_SQUASHFS}.tmp" \
    -comp zstd -Xcompression-level 19 -all-root -noappend >/dev/null
mv "${OUT_SQUASHFS}.tmp" "${OUT_SQUASHFS}"

echo "[+] Ready: ${OUT_SQUASHFS} ($(du -h "${OUT_SQUASHFS}" | cut -f1))"
ls -lh "${OUT_SQUASHFS}"
