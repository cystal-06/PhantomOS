import com.sun.net.httpserver.HttpExchange;
import com.sun.net.httpserver.HttpServer;
import java.io.BufferedWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.management.ManagementFactory;
import java.net.InetSocketAddress;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardOpenOption;
import java.time.Instant;
import java.util.List;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicLong;

public class PhantomBackendServer {
    private static final int PORT = Integer.parseInt(System.getProperty("server.port", "8080"));
    private static final Path DATA_DIR = Paths.get(System.getProperty("phantom.data.dir", "/var/lib/data"));
    private static final Path LOG_DIR = Paths.get(System.getProperty("phantom.log.dir", "/var/log/backend"));
    private static final Path DATA_FILE = DATA_DIR.resolve("backend-items.txt");
    private static final Path LOG_FILE = LOG_DIR.resolve("backend.log");
    private static final AtomicLong REQ_COUNT = new AtomicLong(0);
    private static final AtomicLong ITEM_SEQ = new AtomicLong(0);
    private static final Object IO_LOCK = new Object();

    public static void main(String[] args) throws Exception {
        Files.createDirectories(DATA_DIR);
        Files.createDirectories(LOG_DIR);
        if (!Files.exists(DATA_FILE)) {
            Files.writeString(DATA_FILE, "1|PhantomOS Stateless Seed Item\n", StandardCharsets.UTF_8);
            ITEM_SEQ.set(1);
        } else {
            ITEM_SEQ.set(Files.readAllLines(DATA_FILE, StandardCharsets.UTF_8).size());
        }

        HttpServer server = HttpServer.create(new InetSocketAddress("0.0.0.0", PORT), 1024);
        int threads = Math.max(8, Runtime.getRuntime().availableProcessors() * 4);
        server.setExecutor(Executors.newFixedThreadPool(threads));

        server.createContext("/", PhantomBackendServer::handleRoot);
        server.createContext("/api/health", PhantomBackendServer::handleHealth);
        server.createContext("/api/items", PhantomBackendServer::handleItems);
        server.createContext("/api/compute", PhantomBackendServer::handleCompute);

        logLine("INFO", "PhantomBackendServer listening on 0.0.0.0:" + PORT
                + " (threads=" + threads + ", data=" + DATA_DIR + ", log=" + LOG_DIR + ")");
        server.start();
    }

    private static void handleRoot(HttpExchange ex) throws IOException {
        if (!"/".equals(ex.getRequestURI().getPath())) {
            sendJson(ex, 404, "{\"error\":\"Not Found\"}");
            return;
        }
        REQ_COUNT.incrementAndGet();
        String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>"
                + "<title>PhantomOS Backend Service</title>"
                + "<style>body{margin:0;background:#0b0e18;color:#cdd6f4;font-family:sans-serif;padding:32px}"
                + ".card{max-width:720px;margin:auto;background:#161b2c;border:1px solid #2b324b;border-radius:14px;padding:24px}"
                + "h1{margin:0 0 8px;color:#89b4fa}code{background:#0d101b;padding:2px 6px;border-radius:5px;color:#a6e3a1}"
                + "a{color:#89b4fa;text-decoration:none}li{margin:8px 0}</style></head><body><div class='card'>"
                + "<h1>PhantomOS Backend Runtime (:8080)</h1>"
                + "<p>Stateless Micro-OS Backend Test Service • Java " + escapeJson(System.getProperty("java.version")) + "</p>"
                + "<ul>"
                + "<li><code>GET</code> <a href='/api/health'>/api/health</a> — Health, Uptime &amp; RAM Disk paths</li>"
                + "<li><code>GET/POST/DELETE</code> <a href='/api/items'>/api/items</a> — RAM Disk I/O store (<code>" + DATA_FILE + "</code>)</li>"
                + "<li><code>GET</code> <a href='/api/compute?n=20000'>/api/compute?n=20000</a> — CPU benchmark endpoint</li>"
                + "</ul>"
                + "<p>Total requests served: <b>" + REQ_COUNT.get() + "</b> • Logs: <code>" + LOG_FILE + "</code></p>"
                + "</div></body></html>";
        byte[] b = html.getBytes(StandardCharsets.UTF_8);
        ex.getResponseHeaders().set("Content-Type", "text/html; charset=utf-8");
        ex.sendResponseHeaders(200, b.length);
        try (OutputStream os = ex.getResponseBody()) {
            os.write(b);
        }
    }

    private static void handleHealth(HttpExchange ex) throws IOException {
        long reqs = REQ_COUNT.incrementAndGet();
        long uptime = ManagementFactory.getRuntimeMXBean().getUptime();
        long freeMb = Runtime.getRuntime().freeMemory() / (1024 * 1024);
        long totalMb = Runtime.getRuntime().totalMemory() / (1024 * 1024);
        String json = String.format(
                "{\"status\":\"UP\",\"service\":\"PhantomBackend\",\"port\":%d,\"java\":\"%s\","
                        + "\"dataDir\":\"%s\",\"logDir\":\"%s\",\"requests\":%d,\"uptimeMs\":%d,"
                        + "\"heapUsedMb\":%d,\"heapTotalMb\":%d}",
                PORT, escapeJson(System.getProperty("java.version")),
                escapeJson(DATA_DIR.toString()), escapeJson(LOG_DIR.toString()),
                reqs, uptime, Math.max(0, totalMb - freeMb), totalMb);
        sendJson(ex, 200, json);
    }

    private static void handleItems(HttpExchange ex) throws IOException {
        long reqs = REQ_COUNT.incrementAndGet();
        String method = ex.getRequestMethod();
        if ("GET".equalsIgnoreCase(method)) {
            List<String> lines;
            synchronized (IO_LOCK) {
                lines = Files.exists(DATA_FILE)
                        ? Files.readAllLines(DATA_FILE, StandardCharsets.UTF_8)
                        : List.of();
            }
            StringBuilder sb = new StringBuilder();
            sb.append("{\"count\":").append(lines.size()).append(",\"items\":[");
            int added = 0;
            int limit = Math.min(lines.size(), 100);
            for (int i = lines.size() - limit; i < lines.size(); i++) {
                String line = lines.get(i).trim();
                if (line.isEmpty()) continue;
                int sep = line.indexOf('|');
                String id = sep > 0 ? line.substring(0, sep) : String.valueOf(i + 1);
                String name = sep > 0 ? line.substring(sep + 1) : line;
                if (added++ > 0) sb.append(',');
                sb.append("{\"id\":\"").append(escapeJson(id)).append("\",\"name\":\"")
                  .append(escapeJson(name)).append("\"}");
            }
            sb.append("]}");
            sendJson(ex, 200, sb.toString());
        } else if ("POST".equalsIgnoreCase(method)) {
            String body = readBody(ex.getRequestBody());
            String name = extractField(body, "name");
            if (name.isEmpty()) name = "payload-" + reqs;
            long id = ITEM_SEQ.incrementAndGet();
            String rec = id + "|" + name.replace('\n', ' ').replace('|', ' ') + "\n";
            synchronized (IO_LOCK) {
                try (BufferedWriter bw = Files.newBufferedWriter(DATA_FILE, StandardCharsets.UTF_8,
                        StandardOpenOption.CREATE, StandardOpenOption.APPEND)) {
                    bw.write(rec);
                }
            }
            if ((id % 100) == 0 || id <= 5) {
                logLine("INFO", "POST /api/items id=" + id + " req=" + reqs);
            }
            sendJson(ex, 201, String.format("{\"id\":%d,\"name\":\"%s\",\"storedIn\":\"tmpfs\"}",
                    id, escapeJson(name)));
        } else if ("DELETE".equalsIgnoreCase(method)) {
            synchronized (IO_LOCK) {
                Files.deleteIfExists(DATA_FILE);
                ITEM_SEQ.set(0);
            }
            logLine("INFO", "DELETE /api/items cleared RAM Disk store");
            sendJson(ex, 200, "{\"cleared\":true}");
        } else {
            sendJson(ex, 405, "{\"error\":\"Method Not Allowed\"}");
        }
    }

    private static void handleCompute(HttpExchange ex) throws IOException {
        REQ_COUNT.incrementAndGet();
        int n = 20000;
        String q = ex.getRequestURI().getQuery();
        if (q != null && q.startsWith("n=")) {
            try {
                n = Math.max(100, Math.min(200000, Integer.parseInt(q.substring(2).split("&")[0])));
            } catch (NumberFormatException ignored) {
            }
        }
        long t0 = System.nanoTime();
        int primes = 0;
        for (int num = 2; num <= n; num++) {
            boolean ok = true;
            for (int d = 2; d * d <= num; d++) {
                if (num % d == 0) { ok = false; break; }
            }
            if (ok) primes++;
        }
        double ms = (System.nanoTime() - t0) / 1e6;
        sendJson(ex, 200, String.format("{\"n\":%d,\"primes\":%d,\"computeMs\":%.3f}", n, primes, ms));
    }

    private static void sendJson(HttpExchange ex, int code, String body) throws IOException {
        byte[] b = body.getBytes(StandardCharsets.UTF_8);
        ex.getResponseHeaders().set("Content-Type", "application/json; charset=utf-8");
        ex.sendResponseHeaders(code, b.length);
        try (OutputStream os = ex.getResponseBody()) {
            os.write(b);
        }
    }

    private static String readBody(InputStream is) throws IOException {
        byte[] buf = is.readNBytes(4096);
        return new String(buf, StandardCharsets.UTF_8).trim();
    }

    private static String extractField(String json, String key) {
        if (json == null || json.isEmpty()) return "";
        String needle = "\"" + key + "\"";
        int idx = json.indexOf(needle);
        if (idx < 0) return json.length() <= 64 ? json : json.substring(0, 64);
        int colon = json.indexOf(':', idx + needle.length());
        int q1 = json.indexOf('"', colon + 1);
        int q2 = q1 >= 0 ? json.indexOf('"', q1 + 1) : -1;
        if (q1 >= 0 && q2 > q1) return json.substring(q1 + 1, q2);
        return "";
    }

    private static void logLine(String level, String msg) {
        String line = Instant.now() + " [" + level + "] " + msg + "\n";
        synchronized (IO_LOCK) {
            try {
                Files.writeString(LOG_FILE, line, StandardCharsets.UTF_8,
                        StandardOpenOption.CREATE, StandardOpenOption.APPEND);
            } catch (IOException ignored) {
            }
        }
    }

    private static String escapeJson(String s) {
        if (s == null) return "";
        return s.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", " ");
    }
}
