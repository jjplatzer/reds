import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

import javax.jms.JMSException;
import javax.jms.TextMessage;
import java.io.IOException;
import java.lang.reflect.Proxy;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Instant;
import java.util.ArrayList;
import java.util.concurrent.Callable;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;
import static org.junit.jupiter.api.Assertions.*;

class SharedTest {
    @TempDir Path dir;
    final Instant now = Instant.parse("2026-11-19T14:39:59Z");

    TextMessage message(String body, String id, Runnable ack) {
        return (TextMessage) Proxy.newProxyInstance(getClass().getClassLoader(),
                new Class<?>[]{TextMessage.class}, (proxy, method, args) -> switch (method.getName()) {
                    case "getText" -> body;
                    case "getJMSMessageID" -> id;
                    case "getJMSTimestamp" -> now.toEpochMilli();
                    case "getJMSRedelivered" -> false;
                    case "acknowledge" -> { ack.run(); yield null; }
                    default -> throw new JMSException("Unexpected call: " + method.getName());
                });
    }

    @Test void concurrentQueuesKeepEveryPositionAndRecoverWithLegacySpool() throws Exception {
        var config = Delivery.JSON.createArrayNode();
        for (int i = 0; i < 15; i++) {
            Path spool = Files.createDirectory(dir.resolve("q" + i));
            config.addObject().put("queue", "queue-" + i).put("spool", spool.toString());
        }
        Path path = dir.resolve("queues.json");
        Delivery.JSON.writeValue(path.toFile(), config);
        var tasks = new ArrayList<Callable<Void>>();
        for (var q : Shared.read(path)) tasks.add(() -> {
            var spool = new Spool(q.spool(), 0);
            var bodies = new ArrayList<String>();
            var count = new AtomicInteger();
            for (int n = 0; n < 24; n++) {
                String body = "<TATrackAndFlightPlan><src>N90</src><record><track><trackNum>7</trackNum>"
                        + "<lon>-" + n + "</lon></track></record></TATrackAndFlightPlan>";
                bodies.add(body);
                Recorder.record(Main.ARCHIVE, spool, message(body, q.queue() + "-" + n,
                        count::incrementAndGet), now, q.queue() + "-writer", n + 1, q.queue());
            }
            assertEquals(bodies.size(), count.get());
            new Spool(q.spool(), 0); // Same startup recovery as the single-queue service.
            try (var files = Files.newDirectoryStream(q.spool(), "*.ready")) {
                var file = files.iterator().next();
                assertTrue(Upload.key("tais", file).startsWith("tais/v1/N90/2026/11/19/14/1435-"));
                var lines = Files.readAllLines(file);
                assertEquals(bodies.size(), lines.size());
                for (int n = 0; n < lines.size(); n++) {
                    var row = Delivery.JSON.readTree(lines.get(n));
                    assertEquals(bodies.get(n), row.get("body").asText());
                    assertEquals(q.queue(), row.get("queue").asText());
                    assertEquals(q.queue() + "-" + n, row.get("messageId").asText());
                    assertEquals(n + 1, row.get("sequence").asInt());
                }
            }
            return null;
        });
        try (var pool = Executors.newFixedThreadPool(tasks.size())) {
            for (var result : pool.invokeAll(tasks)) result.get();
        }
    }

    @Test void failedWriteIsUnacknowledgedAndAckFailureLeavesRecoverableDelivery() throws Exception {
        var ack = new AtomicInteger();
        var msg = message("<status/>", "ID:1", ack::incrementAndGet);
        var full = new Spool(dir, Long.MAX_VALUE);
        assertThrows(IOException.class, () -> Recorder.record(Main.ARCHIVE, full, msg, now, "w", 1, "q"));
        assertEquals(0, ack.get());
        var spool = new Spool(dir, 0);
        var interrupted = message("<status/>", "ID:1", () -> { throw new IllegalStateException("ack failed"); });
        assertThrows(IllegalStateException.class, () ->
                Recorder.record(Main.ARCHIVE, spool, interrupted, now, "w", 2, "q"));
        Recorder.record(Main.ARCHIVE, spool, msg, now, "w", 3, "q");
        new Spool(dir, 0);
        try (var files = Files.newDirectoryStream(dir, "*.ready")) {
            var lines = Files.readAllLines(files.iterator().next());
            assertEquals(2, lines.size());
            for (var line : lines) assertEquals("ID:1", Delivery.JSON.readTree(line).get("messageId").asText());
        }
        assertEquals(1, ack.get());
    }

    @Test void resolvesDefaultAndOverriddenBrokerBeforeStartup() throws Exception {
        var entries = Delivery.JSON.createArrayNode();
        entries.addObject().put("queue", "a").put("spool", dir.toString());
        entries.addObject().put("queue", "b").put("spool", Files.createDirectory(dir.resolve("b")).toString())
                .put("jmsUrlEnv", "SECONDARY");
        Path config = dir.resolve("queues.json");
        Delivery.JSON.writeValue(config.toFile(), entries);
        var queues = Shared.read(config);
        var env = java.util.Map.of("TAIS_JMS_URL", "smfs://primary:55443", "SECONDARY", "smfs://secondary:55443");
        var urls = Shared.brokerUrls(queues, env);
        assertEquals(env.get("TAIS_JMS_URL"), urls.get(queues.get(0)));
        assertEquals(env.get("SECONDARY"), urls.get(queues.get(1)));
        for (var key : env.keySet()) {
            var missing = new java.util.HashMap<>(env);
            missing.remove(key);
            assertTrue(assertThrows(IllegalArgumentException.class,
                    () -> Shared.brokerUrls(queues, missing)).getMessage().contains(key));
        }
        assertThrows(IllegalArgumentException.class, () -> Shared.brokerUrls(queues,
                java.util.Map.of("TAIS_JMS_URL", " ", "SECONDARY", "smfs://secondary")));
        assertThrows(IllegalArgumentException.class, () -> Shared.brokerUrls(queues,
                java.util.Map.of("TAIS_JMS_URL", "smfs://primary", "SECONDARY", ",")));
    }

    @Test void rejectDuplicateQueuesAndAliasedSpoolsBeforeStartingConsumers() throws Exception {
        var link = Files.createSymbolicLink(dir.resolve("alias"), dir);
        var path = dir.resolve("queues.json");
        var entries = Delivery.JSON.createArrayNode();
        entries.addObject().put("queue", "a").put("spool", dir.toString());
        var second = entries.addObject().put("queue", "b").put("spool", link.toString());
        Delivery.JSON.writeValue(path.toFile(), entries);
        assertThrows(IllegalArgumentException.class, () -> Shared.read(path));
        second.put("queue", "a").put("spool", Files.createDirectory(dir.resolve("b")).toString());
        Delivery.JSON.writeValue(path.toFile(), entries);
        assertThrows(IllegalArgumentException.class, () -> Shared.read(path));
    }
}
