import javax.jms.*;
import java.io.*;
import java.nio.charset.StandardCharsets;

record Payload(String encoding, Object body) {
    static Payload read(Message message, int limit) throws IOException, JMSException {
        if (message instanceof TextMessage text) {
            String value = text.getText();
            if (value != null && (value.length() > limit || value.getBytes(StandardCharsets.UTF_8).length > limit))
                throw new IOException("Text delivery exceeds recorder limit");
            return new Payload("text", value);
        }
        if (!(message instanceof BytesMessage bytes))
            throw new IOException("Unsupported JMS body type: " + message.getClass().getName());
        long size = bytes.getBodyLength();
        if (size < 0 || size > limit) throw new IOException("Byte delivery outside recorder limit: " + size);
        byte[] data = new byte[(int) size], chunk = new byte[8192];
        for (int offset = 0; offset < data.length;) {
            int n = bytes.readBytes(chunk, Math.min(chunk.length, data.length - offset));
            if (n <= 0) throw new EOFException("Short JMS byte delivery");
            System.arraycopy(chunk, 0, data, offset, n);
            offset += n;
        }
        return new Payload("base64", data);
    }
}
