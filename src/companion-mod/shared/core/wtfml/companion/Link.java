package wtfml.companion;

import com.google.gson.JsonObject;
import com.google.gson.JsonParser;
import java.io.*;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.function.Consumer;
import java.util.function.Supplier;
import java.util.logging.Level;
import java.util.logging.Logger;

/**
 * 与启动器的本机连接（通信约定 v1）：127.0.0.1 上的 TCP，一行一条 UTF-8 JSON，断了每 5 秒重连。
 * 只用 JDK 8 和 Gson，不引用 Minecraft 与加载器，所有版本共用这一份。
 */
public final class Link {
	static final int PROTOCOL = 1;
	static final int MAX_LINE = 1 << 20;
	static final int RETRY_MS = 5000;

	private final int port;
	private final String token;
	private final Supplier<JsonObject> hello;
	private final Consumer<JsonObject> onMessage;
	private volatile OutputStream out;

	/** 不是由启动器带起来的（没有环境变量）就什么都不做。放在这里，判断时不会牵出按键登记。 */
	public static boolean enabled() {
		return System.getenv("WTFML_BRIDGE_PORT") != null && System.getenv("WTFML_BRIDGE_TOKEN") != null;
	}

	Link(int port, String token, Supplier<JsonObject> hello, Consumer<JsonObject> onMessage) {
		this.port = port;
		this.token = token;
		this.hello = hello;
		this.onMessage = onMessage;
	}

	void start() {
		Thread thread = new Thread(this::run, "wtfml-link");
		thread.setDaemon(true);
		thread.start();
	}

	/** 没连上或发不出去时返回 false，由调用方告诉玩家。 */
	boolean send(JsonObject message) {
		OutputStream stream = out;
		if (stream == null) return false;
		try {
			return write(stream, message);
		} catch (IOException e) {
			out = null;
			return false;
		}
	}

	private static boolean write(OutputStream stream, JsonObject message) throws IOException {
		byte[] line = (message + "\n").getBytes(StandardCharsets.UTF_8);
		if (line.length > MAX_LINE) return false;
		synchronized (stream) {
			stream.write(line);
			stream.flush();
		}
		return true;
	}

	private void run() {
		while (true) {
			try (Socket socket = new Socket()) {
				// 写死 IPv4 回环地址，不走域名解析
				socket.connect(new InetSocketAddress(InetAddress.getByAddress(new byte[] {127, 0, 0, 1}), port), 2000);
				socket.setTcpNoDelay(true);
				InputStream in = new BufferedInputStream(socket.getInputStream());
				OutputStream stream = socket.getOutputStream();
				JsonObject first = hello.get();
				first.addProperty("token", token);
				write(stream, first);
				for (String line; (line = readLine(in)) != null; ) {
					JsonObject message = new JsonParser().parse(line).getAsJsonObject();
					// 收到 welcome 才算连上，之前不发玩家的任何内容
					if ("welcome".equals(type(message))) out = stream;
					else if (out != null) onMessage.accept(message);
				}
			} catch (IOException | RuntimeException e) {
				Logger.getLogger("wtfml_companion").log(Level.FINE, "启动器连接断开", e);
			} finally {
				out = null;
			}
			try {
				Thread.sleep(RETRY_MS);
			} catch (InterruptedException e) {
				return;
			}
		}
	}

	static String type(JsonObject message) {
		return message.has("type") ? message.get("type").getAsString() : "";
	}

	/** BufferedReader.readLine 不限长度，这里超过 1 MiB 就断开。 */
	private static String readLine(InputStream in) throws IOException {
		ByteArrayOutputStream line = new ByteArrayOutputStream();
		for (int b; (b = in.read()) != '\n'; ) {
			if (b < 0) return null;
			if (line.size() >= MAX_LINE) throw new IOException("一行超过 1 MiB");
			line.write(b);
		}
		return new String(line.toByteArray(), StandardCharsets.UTF_8);
	}
}
