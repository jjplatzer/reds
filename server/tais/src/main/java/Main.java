import java.nio.file.Path;

public final class Main {
    static final Recorder.Handler ARCHIVE = (spool, message, now, writer, sequence, queue) -> {
        Delivery delivery = Delivery.read(message, now, writer, sequence, queue);
        spool.append(delivery.facility(), Delivery.JSON.writeValueAsBytes(delivery), now);
    };

    public static void main(String[] args) throws Exception {
        if (args.length == 0) {
            Recorder.run("TAIS", ARCHIVE);
        } else if (args.length == 2 && args[0].equals("--queues")) {
            Shared.run(Path.of(args[1]));
        } else if (args.length == 2 && args[0].equals("--drain")) {
            Shared.drain(Path.of(args[1]));
        } else {
            throw new IllegalArgumentException("Usage: java -jar tais.jar [--queues|--drain queues.json]");
        }
    }
}
