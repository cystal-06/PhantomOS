# PhantomOS Backend Runtime Environment
export JAVA_HOME="/opt/backend/jre"
export JMETER_HOME="/opt/backend/jmeter"
if [ -d "${JAVA_HOME}/bin" ]; then
    export PATH="${JAVA_HOME}/bin:${JMETER_HOME}/bin:/opt/backend/bin:${PATH}"
fi
ulimit -n 65536 2>/dev/null || true
