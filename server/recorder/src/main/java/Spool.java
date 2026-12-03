import java.io.*;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.file.*;
import java.time.Instant;
import java.util.*;
import static java.nio.file.StandardOpenOption.*;

final class Spool {
    static final long WINDOW = 300, PART_BYTES = 64L << 20;
    private final Path dir;
    private final long reserveBytes;
    private final Map<String, Path> active = new HashMap<>();
    private long window = Long.MIN_VALUE;

    Spool(Path dir) throws IOException {
        this(dir, 256L << 20);
    }

    Spool(Path dir, long reserveBytes) throws IOException {
        this.dir = dir;
        this.reserveBytes = reserveBytes;
        // An unacknowledged delivery may have left one incomplete JSON line.
        try (var files = Files.newDirectoryStream(dir, "*.open")) {
            for (Path path : files) {
                try (var file = new RandomAccessFile(path.toFile(), "rw")) {
                    long end = file.length();
                    byte[] chunk = new byte[8192];
                    outer: while (end > 0) {
                        int n = (int)Math.min(end, chunk.length);
                        end -= n;
                        file.seek(end);
                        file.readFully(chunk, 0, n);
                        for (int i = n - 1; i >= 0; i--) if (chunk[i] == '\n') {
                            end += i + 1;
                            break outer;
                        }
                    }
                    file.setLength(end);
                    file.getChannel().force(true);
                }
                if (Files.size(path) == 0) Files.delete(path);
                else seal(path);
            }
        }
    }

    private void syncDirectory() throws IOException {
        try (var directory = FileChannel.open(dir, READ)) { directory.force(true); }
    }

    private void seal(Path path) throws IOException {
        String name = path.getFileName().toString().replace(".open", ".ready");
        Files.move(path, dir.resolve(name), StandardCopyOption.ATOMIC_MOVE);
        syncDirectory();
    }

    synchronized void rotate(Instant now) throws IOException {
        long start = Math.floorDiv(now.getEpochSecond(), WINDOW) * WINDOW;
        if (start == window) return;
        for (Path path : active.values()) seal(path);
        active.clear();
        window = start;
    }

    synchronized void append(String site, byte[] record, Instant time) throws IOException {
        rotate(time);
        if (Files.getFileStore(dir).getUsableSpace() < reserveBytes)
            throw new IOException("Spool below free-space reserve; leaving delivery unacknowledged");
        Path path = active.get(site);
        if (path == null) {
            path = dir.resolve(window + "_" + site + "_" + UUID.randomUUID() + ".open");
            Files.createFile(path);
            syncDirectory();
            active.put(site, path);
        }
        try (var file = FileChannel.open(path, WRITE, APPEND)) {
            var line = ByteBuffer.wrap(record);
            while (line.hasRemaining()) file.write(line);
            var newline = ByteBuffer.wrap(new byte[]{'\n'});
            while (newline.hasRemaining()) file.write(newline);
            file.force(true);
        }
        if (Files.size(path) >= PART_BYTES) {
            seal(path);
            active.remove(site);
        }
    }
}
