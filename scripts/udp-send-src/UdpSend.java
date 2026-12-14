import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.InputStreamReader;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;

/**
 * UdpSend — tiny on-device UDP forwarder for the USB demo path.
 *
 * Reads base64 lines from stdin (one datagram per line, produced by
 * scripts/udp-over-adb.py on the PC), decodes each to binary, and sends it
 * as a single UDP datagram to HOST:PORT (on-device loopback by default).
 *
 * Why this exists: `adb reverse`/`forward` tunnel TCP only, and toybox
 * `nc` on older Android (e.g. Horizonpay K11, API 25) has no UDP mode.
 * This helper runs on the phone via `app_process` so frames can travel
 * PC (Docker bridge) -> adb shell stdin -> phone loopback UDP -> companion.
 *
 * Build (PC, JDK 17 + Android SDK d8):
 *   javac -source 8 -target 8 UdpSend.java
 *   d8 --output udp-send.jar UdpSend.class   (or: dx / d8.bat on Windows)
 *   adb push udp-send.jar /data/local/tmp/
 *
 * Run on device (dalvikvm — app_process aborts on some API 25 builds):
 *   dalvikvm -cp /data/local/tmp/udp-send.dex UdpSend 127.0.0.1 9876
 *
 * Pure java.* APIs only — no Android framework classes required.
 */
public class UdpSend {
    public static void main(String[] args) throws Exception {
        String host = args.length > 0 ? args[0] : "127.0.0.1";
        int port = args.length > 1 ? Integer.parseInt(args[1]) : 9876;

        InetAddress addr = InetAddress.getByName(host);
        DatagramSocket socket = new DatagramSocket();
        BufferedReader in = new BufferedReader(new InputStreamReader(System.in));
        System.err.println("UdpSend -> " + host + ":" + port);
        System.err.flush();

        String line;
        long n = 0;
        while ((line = in.readLine()) != null) {
            line = line.trim();
            if (line.isEmpty()) {
                continue;
            }
            byte[] data;
            try {
                data = decodeBase64(line);
            } catch (IllegalArgumentException e) {
                System.err.println("UdpSend: bad base64, skipped (" + e.getMessage() + ")");
                continue;
            }
            DatagramPacket packet = new DatagramPacket(data, data.length, addr, port);
            socket.send(packet);
            n++;
            System.err.println("UdpSend: sent #" + n + " (" + data.length + " bytes)");
            System.err.flush();
        }
        socket.close();
        System.err.println("UdpSend: EOF, forwarded " + n + " datagram(s)");
    }

    /**
     * Minimal base64 decoder (RFC 4648, ignores whitespace).
     * java.util.Base64 needs API 26+; the K11 target is API 25.
     */
    static byte[] decodeBase64(String s) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        int val = 0, valb = -8;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            int d;
            if (c >= 'A' && c <= 'Z') d = c - 'A';
            else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
            else if (c >= '0' && c <= '9') d = c - '0' + 52;
            else if (c == '+') d = 62;
            else if (c == '/') d = 63;
            else if (c == '=') break;
            else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
            else throw new IllegalArgumentException("bad char '" + c + "' at " + i);
            val = (val << 6) | d;
            valb += 6;
            if (valb >= 0) {
                out.write((val >> valb) & 0xFF);
                valb -= 8;
            }
        }
        return out.toByteArray();
    }
}
