import com.github.luben.zstd.ZstdOutputStream;
import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.time.*;
import java.time.format.DateTimeFormatter;
import java.util.*;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.Semaphore;

final class Upload {
    private final String bucket, prefix;
    private final Path dir;
    private static final DateTimeFormatter DATE = DateTimeFormatter.ofPattern("uuuu/MM/dd/HH/HHmm").withZone(ZoneOffset.UTC);

    Upload(Path dir, String bucket, String prefix) { this.dir = dir; this.bucket = bucket; this.prefix = prefix; }

    static String key(String prefix, Path file) {
        String name = file.getFileName().toString().replace(".ready", "");
        int first = name.indexOf('_'), last = name.lastIndexOf('_');
        return prefix + "/v1/" + name.substring(first + 1, last) + "/" + DATE.format(Instant.ofEpochSecond(Long.parseLong(name.substring(0, first))))
                + "-" + name.substring(last + 1) + ".jsonl.zst";
    }

    // The CLI handles AWS credentials and signing. Only one upload is in flight.
    private String aws(String... args) throws IOException, InterruptedException {
        List<String> command = new ArrayList<>(List.of("aws", "s3api"));
        command.addAll(List.of(args));
        Path log = dir.resolve("aws.log");
        var process = new ProcessBuilder(command).redirectErrorStream(true).redirectOutput(log.toFile()).start();
        try {
            if (!process.waitFor(4, TimeUnit.MINUTES)) throw new IOException("S3 command timed out");
            String result = Files.readString(log).strip();
            if (process.exitValue() != 0) throw new IOException(result);
            return result;
        } finally { process.destroyForcibly(); }
    }

    void send(Path file) throws Exception {
        Path compressed = dir.resolve("upload.zst");
        var digest = MessageDigest.getInstance("SHA-256");
        try (var input = Files.newInputStream(file);
             var out = new ZstdOutputStream(new DigestOutputStream(Files.newOutputStream(compressed), digest), 3)) {
            input.transferTo(out);
        }
        String checksum = Base64.getEncoder().encodeToString(digest.digest());
        String key = key(prefix, file);
        try {
            aws("put-object", "--bucket", bucket, "--key", key, "--body", compressed.toString(),
                    "--if-none-match", "*", "--checksum-algorithm", "SHA256", "--checksum-sha256", checksum);
        } catch (IOException error) {
            if (!error.getMessage().contains("PreconditionFailed")) throw error;
        }
        String stored = aws("head-object", "--bucket", bucket, "--key", key, "--checksum-mode", "ENABLED",
                "--query", "ChecksumSHA256", "--output", "text");
        if (!checksum.equals(stored)) throw new IOException("S3 checksum mismatch: " + key);
        Files.delete(compressed);
        Files.delete(file);
        System.out.println("Archived " + key);
    }

    void run(Semaphore slots) {
        while (!Thread.currentThread().isInterrupted()) {
            boolean failed = false;
            try (var files = Files.newDirectoryStream(dir, "*.ready")) {
                for (Path file : files) {
                    slots.acquire();
                    try { send(file); }
                    finally { slots.release(); }
                }
            } catch (InterruptedException stop) { return; }
            catch (Exception e) { System.err.println("Upload pending: " + e.getMessage()); failed = true; }
            try { Thread.sleep(failed ? 15000 : 1000); }
            catch (InterruptedException stop) { return; }
        }
    }
}
