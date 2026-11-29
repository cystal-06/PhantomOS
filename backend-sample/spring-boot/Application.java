package edu.vku.phantom;

import org.springframework.boot.SpringApplication;
import org.springframework.boot.autoconfigure.SpringBootApplication;
import org.springframework.web.bind.annotation.*;

import java.io.IOException;
import java.nio.file.*;
import java.util.*;

@SpringBootApplication
@RestController
@RequestMapping("/api")
public class Application {
    private static final Path DATA_FILE = Paths.get("/var/lib/data/spring-items.txt");

    public static void main(String[] args) {
        SpringApplication.run(Application.class, args);
    }

    @GetMapping("/health")
    public Map<String, Object> health() {
        return Map.of("status", "UP", "runtime", "Spring Boot", "ramDisk", "/var/lib/data");
    }

    @GetMapping("/items")
    public List<String> list() throws IOException {
        return Files.exists(DATA_FILE) ? Files.readAllLines(DATA_FILE) : List.of();
    }

    @PostMapping("/items")
    public Map<String, Object> add(@RequestBody Map<String, String> body) throws IOException {
        Files.createDirectories(DATA_FILE.getParent());
        String item = body.getOrDefault("name", "item-" + System.currentTimeMillis());
        Files.writeString(DATA_FILE, item + "\n", StandardOpenOption.CREATE, StandardOpenOption.APPEND);
        return Map.of("saved", item, "storage", DATA_FILE.toString());
    }
}
