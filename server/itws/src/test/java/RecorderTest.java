import com.solacesystems.jms.message.*;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.time.Instant;
import java.util.*;
import java.util.zip.GZIPOutputStream;
import static org.junit.jupiter.api.Assertions.*;

class RecorderTest {
    @TempDir Path dir;
    final Instant time = Instant.parse("2026-11-26T16:14:59Z");

    @Test void multiSiteAndRollover() throws Exception {
        var spool = new Spool(dir, 1 << 20);
        var message = new SolTextMessage();
        String body = "<itws_msg xmlns='urn:itws'><product_header><product_header_itws_sites>SDF, n90 SDF</product_header_itws_sites>"
                + "<product_header_airports>JFK</product_header_airports></product_header><precip/></itws_msg>";
        message.setText(body);
        message.setStringProperty("ITWSsite", "SDF");
        message.setIntProperty("productID", 9850);
        message.setJMSMessageID("ID:test");
        Delivery.archive(spool, message, time, "writer", 1, "all-sites");
        message.setText("<unparsed");
        message.setStringProperty("ITWSsite", "LAX");
        Delivery.archive(spool, message, time.plusSeconds(1), "writer", 2, "all-sites");
        new Spool(dir, 1 << 20); // Recover the current window after a restart.
        var sites = new TreeSet<String>();
        try (var files = Files.newDirectoryStream(dir, "*.ready")) {
            for (var file : files) {
                String key = Upload.key("itws", file);
                var row = Delivery.JSON.readTree(Files.readAllBytes(file));
                String site = key.split("/")[2];
                assertTrue(sites.add(site));
                assertTrue(key.startsWith("itws/v1/"+site+"/2026/11/26/16/"+(site.equals("LAX")?"1615-":"1610-")));
                assertEquals(site.equals("LAX")?"<unparsed":body, row.get("body").asText());
                assertEquals(9850, row.at("/headers/productID").intValue());
                assertEquals("ID:test", row.get("messageId").asText());
            }
        }
        assertEquals(Set.of("N90","SDF","LAX"), sites);
    }

    @Test void exhaustedSpool() throws Exception {
        var spool = new Spool(dir, Long.MAX_VALUE);
        assertThrows(IOException.class, () -> spool.append("SDF", new byte[0], time));
        try (var files = Files.list(dir)) { assertEquals(0, files.count()); }
    }

    @Test void binaryAndUnknown() throws Exception {
        var spool = new Spool(dir, 1 << 20);
        var stream = new ByteArrayOutputStream();
        try (var gz = new GZIPOutputStream(stream)) {
            gz.write("<itws_msg><product_header><product_header_itws_sites>ABC_X</product_header_itws_sites></product_header></itws_msg>".getBytes(StandardCharsets.UTF_8));
        }
        for (byte[] data : List.of(stream.toByteArray(), new byte[]{0,1,2})) {
            var message = new SolBytesMessage();
            message.setStringProperty("ITWSsite", "../bad");
            message.writeBytes(data);
            message.reset();
            Delivery.archive(spool, message, time, "writer", data.length, "queue");
        }
        spool.rotate(time.plusSeconds(1));
        var seen = new TreeSet<String>();
        try (var files = Files.newDirectoryStream(dir,"*.ready")) {
            for (var file : files) {
                String site = Upload.key("itws", file).split("/")[2];
                seen.add(site);
                var row = Delivery.JSON.readTree(Files.readAllBytes(file));
                assertEquals("base64", row.get("encoding").asText());
                assertArrayEquals(site.equals("unknown") ? new byte[]{0,1,2} : stream.toByteArray(), row.get("body").binaryValue());
            }
        }
        assertEquals(Set.of("ABC_X","unknown"), seen);
    }
}
