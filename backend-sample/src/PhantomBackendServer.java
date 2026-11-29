import com.sun.net.httpserver.HttpExchange;
import com.sun.net.httpserver.HttpServer;
import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.management.ManagementFactory;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardOpenOption;
import java.sql.Connection;
import java.sql.DriverManager;
import java.sql.PreparedStatement;
import java.sql.ResultSet;
import java.sql.SQLException;
import java.sql.Statement;
import java.time.Instant;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicLong;

public class PhantomBackendServer {
    private static final int PORT = Integer.parseInt(System.getProperty("server.port", "8080"));
    private static final Path DATA_DIR = Paths.get(System.getProperty("phantom.data.dir", "/var/lib/data"));
    private static final Path LOG_DIR = Paths.get(System.getProperty("phantom.log.dir", "/var/log/backend"));
    private static final Path DB_FILE = DATA_DIR.resolve("phantom.db");
    private static final Path LOG_FILE = LOG_DIR.resolve("backend.log");
    private static final String REDIS_HOST = System.getProperty("phantom.redis.host", "127.0.0.1");
    private static final int REDIS_PORT = Integer.parseInt(System.getProperty("phantom.redis.port", "6379"));
    private static final AtomicLong REQ_COUNT = new AtomicLong(0);
    private static final Object IO_LOCK = new Object();
    private static final Object DB_LOCK = new Object();
    private static Connection dbConn;

    public static void main(String[] args) throws Exception {
        Files.createDirectories(DATA_DIR);
        Files.createDirectories(LOG_DIR);
        initDatabase();

        HttpServer server = HttpServer.create(new InetSocketAddress("0.0.0.0", PORT), 1024);
        int threads = Math.max(8, Runtime.getRuntime().availableProcessors() * 4);
        server.setExecutor(Executors.newFixedThreadPool(threads));

        server.createContext("/", PhantomBackendServer::handleRoot);
        server.createContext("/api/health", PhantomBackendServer::handleHealth);
        server.createContext("/api/items", PhantomBackendServer::handleItems);
        server.createContext("/api/cache", PhantomBackendServer::handleCache);
        server.createContext("/api/compute", PhantomBackendServer::handleCompute);

        logLine("INFO", "PhantomBackendServer listening on 0.0.0.0:" + PORT
                + " (threads=" + threads + ", sqlite=" + DB_FILE + ", redis=" + REDIS_HOST + ":" + REDIS_PORT + ")");
        server.start();
    }

    private static void initDatabase() throws SQLException {
        synchronized (DB_LOCK) {
            dbConn = DriverManager.getConnection("jdbc:sqlite:" + DB_FILE.toAbsolutePath());
            try (Statement st = dbConn.createStatement()) {
                st.execute("PRAGMA journal_mode=WAL");
                st.execute("PRAGMA synchronous=OFF");
                st.execute("PRAGMA temp_store=MEMORY");
                st.execute("PRAGMA busy_timeout=5000");
                st.execute("CREATE TABLE IF NOT EXISTS items ("
                        + "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                        + "name TEXT NOT NULL, "
                        + "created_at TEXT NOT NULL)");
                try (ResultSet rs = st.executeQuery("SELECT COUNT(*) FROM items")) {
                    if (rs.next() && rs.getLong(1) == 0) {
                        try (PreparedStatement ps = dbConn.prepareStatement(
                                "INSERT INTO items(name, created_at) VALUES (?, ?)")) {
                            ps.setString(1, "PhantomOS Stateless Seed Item");
                            ps.setString(2, Instant.now().toString());
                            ps.executeUpdate();
                        }
                    }
                }
            }
        }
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
                + ".card{max-width:760px;margin:auto;background:#161b2c;border:1px solid #2b324b;border-radius:14px;padding:24px}"
                + "h1{margin:0 0 8px;color:#89b4fa}code{background:#0d101b;padding:2px 6px;border-radius:5px;color:#a6e3a1}"
                + "a{color:#89b4fa;text-decoration:none}li{margin:8px 0}</style></head><body><div class='card'>"
                + "<h1>PhantomOS Backend Runtime (:8080)</h1>"
                + "<p>Stateless Micro-OS Backend Test Service • Java " + escapeJson(System.getProperty("java.version")) + "</p>"
                + "<ul>"
                + "<li><code>GET</code> <a href='/api/health'>/api/health</a> — Health, SQLite &amp; Redis status</li>"
                + "<li><code>GET/POST/DELETE</code> <a href='/api/items'>/api/items</a> — SQLite RAM Disk DB (<code>" + DB_FILE + "</code>)</li>"
                + "<li><code>GET/POST/DELETE</code> <a href='/api/cache?key=demo'>/api/cache</a> — Redis Cache (<code>" + REDIS_HOST + ":" + REDIS_PORT + "</code>)</li>"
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
        String sqliteState = "DOWN";
        long itemCount = 0;
        try {
            synchronized (DB_LOCK) {
                try (Statement st = dbConn.createStatement();
                     ResultSet rs = st.executeQuery("SELECT COUNT(*) FROM items")) {
                    if (rs.next()) {
                        itemCount = rs.getLong(1);
                        sqliteState = "UP";
                    }
                }
            }
        } catch (SQLException ignored) {
        }
        String redisPing = redisCommand("PING");
        String redisState = "PONG".equals(redisPing) ? "UP" : "DOWN";
        String json = String.format(
                "{\"status\":\"UP\",\"service\":\"PhantomBackend\",\"port\":%d,\"java\":\"%s\","
                        + "\"sqlite\":\"%s\",\"dbFile\":\"%s\",\"itemsCount\":%d,"
                        + "\"redis\":\"%s\",\"redisAddr\":\"%s:%d\","
                        + "\"dataDir\":\"%s\",\"logDir\":\"%s\",\"requests\":%d,\"uptimeMs\":%d,"
                        + "\"heapUsedMb\":%d,\"heapTotalMb\":%d}",
                PORT, escapeJson(System.getProperty("java.version")),
                sqliteState, escapeJson(DB_FILE.toString()), itemCount,
                redisState, escapeJson(REDIS_HOST), REDIS_PORT,
                escapeJson(DATA_DIR.toString()), escapeJson(LOG_DIR.toString()),
                reqs, uptime, Math.max(0, totalMb - freeMb), totalMb);
        sendJson(ex, 200, json);
    }

    private static void handleItems(HttpExchange ex) throws IOException {
        long reqs = REQ_COUNT.incrementAndGet();
        String method = ex.getRequestMethod();
        try {
            if ("GET".equalsIgnoreCase(method)) {
                long totalCount = 0;
                StringBuilder itemsJson = new StringBuilder("[");
                synchronized (DB_LOCK) {
                    try (Statement st = dbConn.createStatement()) {
                        try (ResultSet cntRs = st.executeQuery("SELECT COUNT(*) FROM items")) {
                            if (cntRs.next()) totalCount = cntRs.getLong(1);
                        }
                        try (ResultSet rs = st.executeQuery(
                                "SELECT id, name, created_at FROM (SELECT id, name, created_at FROM items ORDER BY id DESC LIMIT 100) ORDER BY id ASC")) {
                            int added = 0;
                            while (rs.next()) {
                                if (added++ > 0) itemsJson.append(',');
                                itemsJson.append("{\"id\":").append(rs.getLong("id"))
                                        .append(",\"name\":\"").append(escapeJson(rs.getString("name")))
                                        .append("\",\"createdAt\":\"").append(escapeJson(rs.getString("created_at")))
                                        .append("\"}");
                            }
                        }
                    }
                }
                itemsJson.append(']');
                sendJson(ex, 200, "{\"engine\":\"sqlite\",\"count\":" + totalCount + ",\"items\":" + itemsJson + "}");
            } else if ("POST".equalsIgnoreCase(method)) {
                String body = readBody(ex.getRequestBody());
                String name = extractField(body, "name");
                if (name.isEmpty()) name = "payload-" + reqs;
                String createdAt = Instant.now().toString();
                long id = 0;
                synchronized (DB_LOCK) {
                    try (PreparedStatement ps = dbConn.prepareStatement(
                            "INSERT INTO items(name, created_at) VALUES (?, ?)", Statement.RETURN_GENERATED_KEYS)) {
                        ps.setString(1, name);
                        ps.setString(2, createdAt);
                        ps.executeUpdate();
                        try (ResultSet keys = ps.getGeneratedKeys()) {
                            if (keys.next()) id = keys.getLong(1);
                        }
                    }
                }
                redisCommand("SET", "phantom:last_item", id + ":" + name);
                redisCommand("INCR", "phantom:items_created");
                if ((id % 100) == 0 || id <= 5) {
                    logLine("INFO", "POST /api/items id=" + id + " req=" + reqs);
                }
                sendJson(ex, 201, String.format("{\"id\":%d,\"name\":\"%s\",\"createdAt\":\"%s\",\"storedIn\":\"sqlite-tmpfs\"}",
                        id, escapeJson(name), escapeJson(createdAt)));
            } else if ("DELETE".equalsIgnoreCase(method)) {
                synchronized (DB_LOCK) {
                    try (Statement st = dbConn.createStatement()) {
                        st.execute("DELETE FROM items");
                        st.execute("DELETE FROM sqlite_sequence WHERE name='items'");
                    }
                }
                redisCommand("DEL", "phantom:last_item", "phantom:items_created");
                logLine("INFO", "DELETE /api/items cleared SQLite table on RAM Disk");
                sendJson(ex, 200, "{\"cleared\":true,\"engine\":\"sqlite\"}");
            } else {
                sendJson(ex, 405, "{\"error\":\"Method Not Allowed\"}");
            }
        } catch (SQLException e) {
            logLine("ERROR", "SQLite error on /api/items: " + e.getMessage());
            sendJson(ex, 500, "{\"error\":\"" + escapeJson(e.getMessage()) + "\"}");
        }
    }

    private static void handleCache(HttpExchange ex) throws IOException {
        REQ_COUNT.incrementAndGet();
        String method = ex.getRequestMethod();
        String key = extractQueryParam(ex.getRequestURI().getRawQuery(), "key");
        if (key.isEmpty()) key = "demo";
        if ("GET".equalsIgnoreCase(method)) {
            String val = redisCommand("GET", "phantom:" + key);
            if (val == null) {
                sendJson(ex, 404, "{\"key\":\"" + escapeJson(key) + "\",\"found\":false}");
            } else {
                sendJson(ex, 200, "{\"key\":\"" + escapeJson(key) + "\",\"value\":\"" + escapeJson(val) + "\",\"engine\":\"redis\"}");
            }
        } else if ("POST".equalsIgnoreCase(method)) {
            String body = readBody(ex.getRequestBody());
            String bodyKey = extractField(body, "key");
            String value = extractField(body, "value");
            if (!bodyKey.isEmpty()) key = bodyKey;
            if (value.isEmpty()) value = "cached-" + Instant.now().toEpochMilli();
            String res = redisCommand("SET", "phantom:" + key, value);
            if ("OK".equals(res)) {
                sendJson(ex, 201, "{\"key\":\"" + escapeJson(key) + "\",\"value\":\"" + escapeJson(value) + "\",\"storedIn\":\"redis\"}");
            } else {
                sendJson(ex, 503, "{\"error\":\"Redis unavailable\"}");
            }
        } else if ("DELETE".equalsIgnoreCase(method)) {
            redisCommand("DEL", "phantom:" + key);
            sendJson(ex, 200, "{\"deleted\":\"" + escapeJson(key) + "\",\"engine\":\"redis\"}");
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

    private static String redisCommand(String... args) {
        try (Socket sock = new Socket()) {
            sock.connect(new InetSocketAddress(REDIS_HOST, REDIS_PORT), 250);
            sock.setSoTimeout(350);
            OutputStream out = new BufferedOutputStream(sock.getOutputStream());
            StringBuilder cmd = new StringBuilder("*").append(args.length).append("\r\n");
            for (String arg : args) {
                byte[] b = arg.getBytes(StandardCharsets.UTF_8);
                cmd.append('$').append(b.length).append("\r\n");
                out.write(cmd.toString().getBytes(StandardCharsets.US_ASCII));
                cmd.setLength(0);
                out.write(b);
                out.write('\r');
                out.write('\n');
            }
            out.flush();
            InputStream in = new BufferedInputStream(sock.getInputStream());
            int prefix = in.read();
            if (prefix < 0) return null;
            String line = readRespLine(in);
            if (prefix == '+' || prefix == ':') return line;
            if (prefix == '$') {
                int len = Integer.parseInt(line);
                if (len < 0) return null;
                byte[] buf = in.readNBytes(len);
                in.read();
                in.read();
                return new String(buf, StandardCharsets.UTF_8);
            }
            return null;
        } catch (Exception ignored) {
            return null;
        }
    }

    private static String readRespLine(InputStream in) throws IOException {
        ByteArrayOutputStream baos = new ByteArrayOutputStream();
        int b;
        while ((b = in.read()) != -1) {
            if (b == '\r') {
                in.read();
                break;
            }
            baos.write(b);
        }
        return baos.toString(StandardCharsets.UTF_8);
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

    private static String extractQueryParam(String rawQuery, String targetKey) {
        if (rawQuery == null || rawQuery.isEmpty()) return "";
        for (String pair : rawQuery.split("&")) {
            int eq = pair.indexOf('=');
            if (eq > 0 && targetKey.equals(pair.substring(0, eq))) {
                return pair.substring(eq + 1);
            }
        }
        return "";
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
        return s.replace("\\", "\\\\").replace("\"", "\\\"")
                .replace("\r", "").replace("\n", " ");
    }
}
