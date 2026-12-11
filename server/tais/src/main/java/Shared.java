import java.nio.channels.FileChannel;
import java.nio.file.StandardOpenOption;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.HashMap;
import java.util.concurrent.Semaphore;

final class Shared {
    record Queue(String queue, Path spool, String jmsUrlEnv, String usernameEnv, String passwordEnv) {}

    static List<Queue> read(Path config) throws Exception {
        var entries = Delivery.JSON.readTree(config.toFile());
        if (entries == null || !entries.isArray() || entries.isEmpty())
            throw new IllegalArgumentException("Expected a non-empty array of TAIS queues");
        var queues = new ArrayList<Queue>();
        var names = new HashSet<String>();
        var paths = new HashSet<Path>();
        for (var entry : entries) {
            String name = entry.path("queue").asText("").strip();
            Path path = Path.of(entry.path("spool").asText(""));
            if (name.isBlank() || !names.add(name) || !path.isAbsolute())
                throw new IllegalArgumentException("Each entry needs a unique queue and absolute spool path");
            // Require existing directories so a typo cannot silently redirect an active spool.
            path = path.toRealPath();
            if (!Files.isDirectory(path) || !Files.isWritable(path) || !paths.add(path))
                throw new IllegalArgumentException("Expected a distinct writable spool for " + name);
            queues.add(new Queue(name, path, entry.path("jmsUrlEnv").asText("TAIS_JMS_URL"),
                    entry.path("usernameEnv").asText("SCDS_USERNAME"),
                    entry.path("passwordEnv").asText("SCDS_PASSWORD")));
        }
        return queues;
    }

    static void drain(Path config) throws Exception {
        String bucket = Recorder.env("TAIS_BUCKET");
        for (var q : read(config)) {
            try (var channel = FileChannel.open(q.spool().resolve("lock"),
                    StandardOpenOption.CREATE, StandardOpenOption.WRITE);
                 var lock = channel.tryLock()) {
                if (lock == null) throw new IllegalStateException("Spool in use: " + q.spool());
                new Spool(q.spool());
                var uploads = new Upload(q.spool(), bucket, "tais");
                try (var files = Files.newDirectoryStream(q.spool(), "*.ready")) {
                    for (var file : files) uploads.send(file);
                }
            }
        }
    }

    static Map<Queue, String> brokerUrls(List<Queue> queues, Map<String, String> env) {
        var urls = new HashMap<Queue, String>();
        for (var q : queues) {
            String url = env.get(q.jmsUrlEnv());
            if (url == null || url.isBlank())
                throw new IllegalArgumentException("Missing " + q.jmsUrlEnv() + " for " + q.queue());
            try {
                // Use Solace's parser to retain support for broker host lists.
                new com.solacesystems.jms.property.HostInfo(url);
            } catch (IllegalArgumentException e) {
                throw new IllegalArgumentException("Invalid broker URL in " + q.jmsUrlEnv() + " for " + q.queue());
            }
            urls.put(q, url);
        }
        return urls;
    }

    static void run(Path config) throws Exception {
        var queues = read(config);
        var urls = brokerUrls(queues, System.getenv());
        String vpn = Recorder.env("TAIS_VPN");
        String bucket = Recorder.env("TAIS_BUCKET");
        for (var q : queues) {
            Recorder.env(q.usernameEnv());
            Recorder.env(q.passwordEnv());
        }
        var uploads = new Semaphore(2, true);
        for (var q : queues) {
            Thread.ofPlatform().name("tais-" + q.queue()).uncaughtExceptionHandler((thread, error) -> {
                System.err.println(thread.getName() + " terminated: " + error);
                System.exit(1);
            }).start(() -> {
                while (true) {
                    try {
                        Recorder.run("TAIS", urls.get(q), vpn, Recorder.env(q.usernameEnv()),
                                Recorder.env(q.passwordEnv()), q.queue(), bucket, q.spool(),
                                Main.ARCHIVE, uploads);
                    } catch (Exception e) {
                        System.err.println("Retrying " + q.queue() + " in 5s: " + e);
                        try { Thread.sleep(5000); }
                        catch (InterruptedException interrupted) {
                            Thread.currentThread().interrupt();
                            throw new IllegalStateException(interrupted);
                        }
                    }
                }
            });
        }
    }
}
