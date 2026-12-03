import com.solacesystems.jms.SolJmsUtility;
import javax.jms.*;
import java.nio.channels.FileChannel;
import java.nio.file.*;
import java.time.Instant;
import java.util.UUID;
import java.util.concurrent.Semaphore;

public final class Recorder {
    interface Handler {
        void append(Spool spool, Message message, Instant now, String writer, long sequence, String queue) throws Exception;
    }
    static String env(String key) {
        String value = System.getenv(key);
        if (value == null || value.isBlank()) throw new IllegalArgumentException("Missing " + key);
        return value;
    }

    static void run(String feed, Handler handler) throws Exception {
        run(feed, env(feed + "_JMS_URL"), env(feed + "_VPN"), env("SCDS_USERNAME"),
                env("SCDS_PASSWORD"), env(feed + "_QUEUE"), env(feed + "_BUCKET"),
                Path.of(env(feed + "_SPOOL")), handler, new Semaphore(1));
    }

    static void run(String feed, String host, String vpn, String username, String password,
                    String queue, String bucket, Path directory, Handler handler,
                    Semaphore uploadSlots) throws Exception {
        var factory = SolJmsUtility.createConnectionFactory();
        factory.setHost(host);
        factory.setReceiveADWindowSize(4);
        factory.setVPN(vpn);
        factory.setUsername(username);
        factory.setPassword(password);
        Path dir = Files.createDirectories(directory);
        String writer = UUID.randomUUID().toString();
        long sequence = 0;
        try (var channel = FileChannel.open(dir.resolve("lock"), StandardOpenOption.CREATE, StandardOpenOption.WRITE);
             var lock = channel.tryLock()) {
            if (lock == null) throw new java.lang.IllegalStateException("Spool is already in use");
            var spool = new Spool(dir);
            var uploads = new Upload(dir, bucket, feed.toLowerCase(java.util.Locale.ROOT));
            var uploader = Thread.ofPlatform().daemon().name("s3-upload-" + queue)
                    .start(() -> uploads.run(uploadSlots));
            try {
                while (true) {
                    try (Connection connection = factory.createConnection();
                         Session session = connection.createSession(false, Session.CLIENT_ACKNOWLEDGE);
                         MessageConsumer consumer = session.createConsumer(session.createQueue(queue))) {
                        connection.start();
                        System.out.println("Connected to " + feed + " queue " + queue);
                        while (true) {
                            Message message = consumer.receive(1000);
                            Instant now = Instant.now();
                            if (message == null) spool.rotate(now);
                            else {
                                record(handler, spool, message, now, writer, ++sequence, queue);
                            }
                        }
                    } catch (JMSException e) {
                        System.err.println("JMS connection interrupted for " + queue + ": " + e.getMessage());
                        spool.rotate(Instant.now());
                        Thread.sleep(5000);
                    }
                }
            } finally {
                uploader.interrupt();
                uploader.join();
            }
        }
    }

    static void record(Handler handler, Spool spool, Message message, Instant now,
                       String writer, long sequence, String queue) throws Exception {
        handler.append(spool, message, now, writer, sequence, queue);
        message.acknowledge();
    }
}
