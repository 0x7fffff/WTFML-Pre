package wtfml.companion;

import com.google.gson.JsonObject;
import com.mojang.blaze3d.platform.InputConstants;
import com.mojang.brigadier.arguments.StringArgumentType;
import com.mojang.brigadier.builder.LiteralArgumentBuilder;
import com.mojang.brigadier.builder.RequiredArgumentBuilder;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Minecraft;
import net.minecraft.network.chat.Component;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

/**
 * 命令、按键和消息分发，全部目标共用。
 * KeyMapping 一构造就进了游戏的按键总表，所以碰这个类之前先看 Link.enabled()。
 */
public final class Companion {
	static final Logger LOG = LoggerFactory.getLogger("wtfml_companion");
	private static final String COMMAND = "wtf";

	private static final KeyMapping ASK = Version.key("ask", InputConstants.KEY_GRAVE);
	private static final KeyMapping PREV = Version.key("prev", InputConstants.KEY_SEMICOLON);
	private static final KeyMapping NEXT = Version.key("next", InputConstants.KEY_APOSTROPHE);
	public static final List<KeyMapping> KEYS = List.of(ASK, PREV, NEXT);

	private static Link link;
	private static volatile JsonObject keyNames;

	/** 每游戏刻在主线程调用。键位的显示名要在窗口建好后、主线程上才取得到，所以第一刻才开始连接。 */
	public static void tick(Minecraft minecraft) {
		// 比显示名而不是键位：第一刻语言表可能还没载好，换语言后名字也会变
		JsonObject names = new JsonObject();
		for (KeyMapping key : KEYS) names.addProperty(key.getName().substring(key.getName().lastIndexOf('.') + 1), key.getTranslatedKeyMessage().getString());
		if (!names.equals(keyNames)) {
			keyNames = names;
			JsonObject message = message("keys");
			message.add("keys", names);
			if (link != null) link.send(message);
		}
		if (link == null) {
			link = new Link(Integer.parseInt(System.getenv("WTFML_BRIDGE_PORT")), System.getenv("WTFML_BRIDGE_TOKEN"), Companion::hello, Companion::receive);
			link.start();
		}
		if (!Version.playing(minecraft)) return;
		while (ASK.consumeClick()) Version.openChat(minecraft, "/" + COMMAND + " ");
		while (PREV.consumeClick()) act("prev");
		while (NEXT.consumeClick()) act("next");
	}

	private static JsonObject hello() {
		JsonObject hello = message("hello");
		hello.addProperty("protocol", Link.PROTOCOL);
		GameData.addVersions(hello);
		hello.add("keys", keyNames);
		return hello;
	}

	private static void act(String action) {
		JsonObject message = message("action");
		message.addProperty("action", action);
		link.send(message);
	}

	/** 命令的写法。Fabric 只拿它做补全和不标红，Forge 和 NeoForge 由各自的客户端命令执行。 */
	public static <S> LiteralArgumentBuilder<S> command() {
		return LiteralArgumentBuilder.<S>literal(COMMAND)
				.executes(context -> ask(""))
				.then(RequiredArgumentBuilder.<S, String>argument("question", StringArgumentType.greedyString())
						.executes(context -> ask(StringArgumentType.getString(context, "question"))));
	}

	/** 是我们的命令就在本地处理并返回 true，调用方不得再发给服务器。 */
	public static boolean handleCommand(String command) {
		if (!command.equals(COMMAND) && !command.startsWith(COMMAND + " ")) return false;
		ask(command.substring(COMMAND.length()));
		return true;
	}

	private static int ask(String question) {
		if (question.isBlank()) {
			tell(Component.translatable("wtfml_companion.usage"));
			return 0;
		}
		JsonObject message = message("ask");
		message.addProperty("text", question.trim());
		message.add("context", GameData.scene());
		if (link == null || !link.send(message)) tell(Component.translatable("wtfml_companion.offline"));
		return 1;
	}

	private static void tell(Component text) {
		if (Minecraft.getInstance().player != null) Minecraft.getInstance().player.sendSystemMessage(text);
	}

	private static void receive(JsonObject message) {
		// 游戏数据只能在主线程上读
		Minecraft.getInstance().execute(() -> {
			switch (Link.type(message)) {
				case "message" -> tell(Component.literal(message.get("text").getAsString()));
				case "query" -> answer(message);
				default -> { }
			}
		});
	}

	private static void answer(JsonObject query) {
		JsonObject result = message("result");
		result.add("id", query.get("id"));
		try {
			JsonObject args = query.has("args") ? query.getAsJsonObject("args") : new JsonObject();
			String name = query.get("name").getAsString();
			CompletableFuture<JsonObject> data = switch (name) {
				case "context" -> CompletableFuture.completedFuture(GameData.context());
				case "items" -> CompletableFuture.completedFuture(GameData.items(args.get("text").getAsString(), limit(args, 20)));
				case "recipes" -> GameData.recipes(args.get("item").getAsString(), args.has("mode") && args.get("mode").getAsString().equals("use"), limit(args, 10));
				default -> throw new IllegalArgumentException("不认识的查询：" + name);
			};
			data.whenComplete((value, error) -> {
				if (error != null) fail(result, error);
				else succeed(result, value);
			});
		} catch (RuntimeException e) {
			fail(result, e);
		}
	}

	private static void succeed(JsonObject result, JsonObject data) {
		result.add("data", data);
		result.addProperty("ok", true);
		if (link.send(result)) return;
		result.remove("data");
		fail(result, "结果超过 1 MiB，请减小 limit");
	}

	private static void fail(JsonObject result, Throwable error) {
		fail(result, String.valueOf(error.getMessage()));
		LOG.warn("取数失败", error);
	}

	private static void fail(JsonObject result, String error) {
		result.addProperty("ok", false);
		result.addProperty("error", error);
		link.send(result);
	}

	private static int limit(JsonObject args, int fallback) {
		return args.has("limit") ? Math.max(1, Math.min(100, args.get("limit").getAsInt())) : fallback;
	}

	static JsonObject message(String type) {
		JsonObject message = new JsonObject();
		message.addProperty("type", type);
		return message;
	}
}
