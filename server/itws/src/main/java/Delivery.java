import com.fasterxml.jackson.databind.ObjectMapper;
import javax.jms.*;
import javax.xml.stream.*;
import java.io.*;
import java.time.Instant;
import java.util.*;
import java.util.zip.GZIPInputStream;

record Delivery(int version, String receivedAt, long sequence, String writer, String queue,
                String messageId, long jmsTimestamp, boolean redelivered, Map<String,Object> headers,
                List<String> sites, String encoding, Object body) {
    static final ObjectMapper JSON = new ObjectMapper();
    private static final int LIMIT = 32 << 20;

    private static List<String> codes(String raw) {
        if (raw == null || raw.isBlank()) return List.of();
        var sites = new TreeSet<String>();
        for (String code : raw.strip().split("[,\\s]+")) {
            if (!code.matches("[A-Za-z0-9_-]{1,32}")) return List.of();
            sites.add(code.toUpperCase(Locale.ROOT));
            if (sites.size() > 64) return List.of();
        }
        return List.copyOf(sites);
    }

    private static List<String> productSites(XMLStreamReader xml) throws XMLStreamException {
        try {
            if (xml.nextTag() != XMLStreamConstants.START_ELEMENT || !xml.getLocalName().equals("itws_msg"))
                return List.of();
            int depth = 1;
            boolean header = false;
            while (xml.hasNext()) {
                switch (xml.next()) {
                    case XMLStreamConstants.START_ELEMENT -> {
                        depth++;
                        if (depth == 2) header = xml.getLocalName().equals("product_header");
                        if (depth == 3 && header && xml.getLocalName().equals("product_header_itws_sites"))
                            return codes(xml.getElementText());
                    }
                    case XMLStreamConstants.END_ELEMENT -> {
                        if (depth-- == 2 && header) return List.of();
                    }
                }
            }
            return List.of();
        } finally { xml.close(); }
    }

    private static List<String> productSites(Payload payload) {
        var factory = XMLInputFactory.newFactory();
        factory.setProperty(XMLInputFactory.SUPPORT_DTD, false);
        factory.setProperty(XMLInputFactory.IS_SUPPORTING_EXTERNAL_ENTITIES, false);
        try {
            if (payload.body() instanceof String text)
                return productSites(factory.createXMLStreamReader(new StringReader(text)));
            if (payload.body() instanceof byte[] bytes) {
                if (bytes.length >= 2 && bytes[0] == (byte)0x1f && bytes[1] == (byte)0x8b) {
                    try (var gzip = new GZIPInputStream(new ByteArrayInputStream(bytes))) {
                        bytes = gzip.readNBytes(LIMIT + 1);
                        if (bytes.length > LIMIT) return List.of();
                    }
                }
                return productSites(factory.createXMLStreamReader(new ByteArrayInputStream(bytes)));
            }
        } catch (XMLStreamException | IOException ignored) {
            // Preserve malformed and non-XML products with their routing properties.
        }
        return List.of();
    }

    static void archive(Spool spool, Message message, Instant time, String writer, long sequence, String queue)
            throws IOException, JMSException {
        var payload = Payload.read(message, LIMIT);
        var headers = new TreeMap<String,Object>();
        var names = message.getPropertyNames();
        while (names.hasMoreElements()) {
            String name = (String)names.nextElement();
            headers.put(name, message.getObjectProperty(name));
        }
        List<String> sites = productSites(payload);
        if (sites.isEmpty() && headers.get("ITWSsite") instanceof String site) sites = codes(site);
        if (sites.isEmpty()) sites = List.of("unknown");
        var record = new Delivery(1, time.toString(), sequence, writer, queue, message.getJMSMessageID(),
                message.getJMSTimestamp(), message.getJMSRedelivered(), headers, sites, payload.encoding(), payload.body());
        byte[] line = JSON.writeValueAsBytes(record);
        for (String site : sites) spool.append(site, line, time);
    }
}
