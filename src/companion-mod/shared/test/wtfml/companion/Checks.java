package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;
import com.mojang.blaze3d.platform.InputConstants;
import com.mojang.brigadier.CommandDispatcher;
import java.io.*;
import java.lang.reflect.Field;
import java.lang.reflect.Proxy;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.function.BiFunction;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Minecraft;
import net.minecraft.client.Options;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.client.resources.language.ClientLanguage;
import net.minecraft.client.resources.language.LanguageManager;
import net.minecraft.locale.Language;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.resources.CloseableResourceManager;
import net.minecraft.server.packs.resources.ReloadableResourceManager;
import net.minecraft.server.packs.resources.Resource;
import net.minecraft.server.packs.resources.ResourceManager;
import net.minecraft.world.item.Items;

/** 不开窗口能验证的部分，五个目标共用。不用 JUnit，Forge 和 NeoForge 在数据生成进程里直接调用。 */
final class Checks {
	/** 玩家在聊天栏输入一条命令（不带斜杠）；返回有没有被我们拦下。 */
	interface Typing {
		boolean type(String command) throws Exception;
	}

	private static final BlockingQueue<Runnable> TASKS = new LinkedBlockingQueue<>();
	private static String chinese = "{\"block.minecraft.piston\":\"活塞\"}";

	static void check(boolean ok, Object what) {
		if (!ok) throw new AssertionError(what);
	}

	/** 不跑构造函数建一个对象，游戏的大类没有窗口建不出来。 */
	@SuppressWarnings("unchecked")
	static <T> T bare(Class<T> type) throws Exception {
		Field unsafe = sun.misc.Unsafe.class.getDeclaredField("theUnsafe");
		unsafe.setAccessible(true);
		return (T) ((sun.misc.Unsafe) unsafe.get(null)).allocateInstance(type);
	}

	static void set(Class<?> owner, Object target, String name, Object value) throws Exception {
		Field field = owner.getDeclaredField(name);
		field.setAccessible(true);
		field.set(target, value);
	}

	/** 只有语言文件和任务队列能用的假客户端。 */
	static Minecraft fakeClient() throws Exception {
		Minecraft minecraft = bare(Minecraft.class);
		ReloadableResourceManager resources = new ReloadableResourceManager(PackType.CLIENT_RESOURCES);
		set(ReloadableResourceManager.class, resources, "resources", languageFiles());
		LanguageManager languages = bare(LanguageManager.class);
		set(LanguageManager.class, languages, "currentCode", "zh_cn");
		set(Minecraft.class, minecraft, "resourceManager", resources);
		set(Minecraft.class, minecraft, "languageManager", languages);
		set(Minecraft.class, minecraft, "gui", bare(Minecraft.class.getDeclaredField("gui").getType()));
		set(net.minecraft.util.thread.BlockableEventLoop.class, minecraft, "pendingRunnables", TASKS);
		set(Minecraft.class, null, "instance", minecraft);
		return minecraft;
	}

	/** 英文用原版 jar 里的，中文只放一条。 */
	private static CloseableResourceManager languageFiles() {
		return (CloseableResourceManager) Proxy.newProxyInstance(Checks.class.getClassLoader(), new Class<?>[] {CloseableResourceManager.class}, (proxy, method, args) -> switch (method.getName()) {
			case "getNamespaces" -> Set.of("minecraft");
			case "getResourceStack" -> switch (args[0].toString()) {
				case "minecraft:lang/en_us.json" -> List.of(new Resource(null, () -> Language.class.getResourceAsStream("/assets/minecraft/lang/en_us.json")));
				case "minecraft:lang/zh_cn.json" -> List.of(new Resource(null, () -> new ByteArrayInputStream(chinese.getBytes(StandardCharsets.UTF_8))));
				default -> List.of();
			};
			default -> null;
		});
	}

	static void texts(ResourceManager resources) {
		ClientLanguage zh = ClientLanguage.loadFrom(resources, List.of("en_us", "zh_cn"), false);
		ClientLanguage en = ClientLanguage.loadFrom(resources, List.of("en_us"), false);
		check(zh.getOrDefault("key.wtfml_companion.next").equals("下一步"), "中文界面文字");
		check(zh.getOrDefault("key.category.wtfml_companion.main").equals("WTFML 提问"), "中文分组名");
		check(en.getOrDefault("key.wtfml_companion.next").equals("Next Step"), "英文界面文字");
	}

	static void chineseNamesFollowReload() {
		check(GameData.chineseName(Items.PISTON).equals("活塞"), "中文名");
		chinese = chinese.replace("活塞", "推杆");
		check(GameData.chineseName(Items.PISTON).equals("活塞"), "没重载就不重读");
		Language.inject(ClientLanguage.loadFrom(Minecraft.getInstance().getResourceManager(), List.of("en_us"), false));
		check(GameData.chineseName(Items.PISTON).equals("推杆"), "重载资源后要跟着变");
		chinese = chinese.replace("推杆", "活塞");
		Language.inject(ClientLanguage.loadFrom(Minecraft.getInstance().getResourceManager(), List.of("en_us"), false));
	}

	/** options 已经走过各加载器自己的登记。打开按键设置时会按分组排序，分组没登记就崩在这里。 */
	static void keysRegistered(Options options) {
		check(Arrays.stream(options.keyMappings).filter(Companion.KEYS::contains).toList().equals(Companion.KEYS), "四个键各登记一次");
		KeyMapping[] sorted = Arrays.copyOf(options.keyMappings, options.keyMappings.length + 1);
		sorted[sorted.length - 1] = Worlds.vanillaKey();
		Arrays.sort(sorted);
		System.out.println("默认键：" + Companion.KEYS.stream().map(key -> key.getName() + "=" + key.saveString()).toList());
	}

	static void commandCompletes() throws Exception {
		CommandDispatcher<Object> commands = new CommandDispatcher<>();
		commands.register(Companion.command());
		check(!commands.parse("wtf 活塞 怎么做？", new Object()).getReader().canRead(), "整句都认得，不标红");
		check(commands.getCompletionSuggestions(commands.parse("wt", new Object())).get().getList().get(0).getText().equals("wtf"), "能补全");
	}

	/** 真实的原版数据包，再叠一个改掉活塞配方的数据包，看取到的是不是改后的。 */
	static void recipes() throws Exception {
		for (boolean edited : new boolean[] {false, true}) {
			BiFunction<String, Boolean, JsonArray> recipes = Worlds.load(edited);
			JsonArray make = recipes.apply("minecraft:piston", false);
			long start = System.nanoTime();
			JsonArray use = recipes.apply("minecraft:piston", true);
			System.out.printf("查一次 %.1f ms%n怎么做：%s%n能做什么：%s%n", (System.nanoTime() - start) / 1e6, make, use);
			check(make.size() == 1, make);
			JsonObject piston = make.get(0).getAsJsonObject();
			check(piston.get("id").getAsString().equals("minecraft:piston"), piston);
			check(piston.get("type").getAsString().equals(edited ? "minecraft:crafting_shapeless" : "minecraft:crafting_shaped"), piston);
			check(piston.toString().contains("minecraft:diamond") == edited, piston);
			check(piston.getAsJsonArray("slots").size() == (edited ? 2 : 9) && piston.has("width") != edited, piston);
			check(piston.getAsJsonObject("result").get("count").getAsInt() == (edited ? 3 : 1), piston);
			check(piston.getAsJsonObject("result").get("zh").getAsString().equals("活塞"), piston);
			check(piston.get("station").getAsString().equals("Crafting Table"), piston);
			check(use.toString().contains("minecraft:sticky_piston"), use);

			String stations = "";
			for (var recipe : recipes.apply("minecraft:iron_ingot", false)) stations += recipe.getAsJsonObject().get("station").getAsString() + ",";
			check(stations.contains("Furnace") && stations.contains("Blast Furnace") && stations.contains("Crafting Table"), stations);

			JsonArray sword = recipes.apply("minecraft:netherite_sword", false);
			check(sword.size() == 1 && sword.get(0).getAsJsonObject().getAsJsonArray("slots").toString().matches(".*netherite_upgrade.*diamond_sword.*netherite_ingot.*"), sword);
			check(recipes.apply("minecraft:iron_chestplate", false).size() == 1, "盔甲纹饰不算做法");
			String redstone = recipes.apply("minecraft:redstone", true).toString();
			check(redstone.contains("minecraft:repeater") && !redstone.contains("armor_trim"), "盔甲纹饰不算红石的用途");
			check(recipes.apply("minecraft:coast_armor_trim_smithing_template", true).size() == 2, "纹饰模板的用途：上纹饰、复制自己");
			check(recipes.apply("minecraft:bedrock", false).size() == 0, "没有配方的物品");
		}
	}

	static void mismatchedJeiIsIgnored() {
		GameData.jei = (stack, use, limit, found) -> { throw new NoSuchMethodError("旧接口"); };
		GameData.addFromJei(Items.PISTON, false, 10, new JsonArray());
		check(GameData.jei == null, "接口对不上就当作没有 JEI");
	}

	private static final class Launcher implements Closeable {
		final Socket socket;
		final BufferedReader in;

		Launcher(ServerSocket server) throws IOException {
			socket = server.accept();
			socket.setSoTimeout(10000);
			in = new BufferedReader(new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8));
		}

		JsonObject read(String type) throws IOException {
			JsonObject message = JsonParser.parseString(in.readLine()).getAsJsonObject();
			check(message.get("type").getAsString().equals(type), message);
			return message;
		}

		void write(String json) throws IOException {
			socket.getOutputStream().write((json + "\n").getBytes(StandardCharsets.UTF_8));
		}

		JsonObject query(String json) throws Exception {
			write("{\"type\":\"query\",\"id\":7," + json + "}");
			TASKS.poll(10, TimeUnit.SECONDS).run(); // 取数要排到主线程上
			JsonObject result = read("result");
			check(result.get("id").getAsInt() == 7, result);
			return result;
		}

		@Override
		public void close() throws IOException {
			socket.close();
		}
	}

	/** 在本机端口上扮演启动器，走一遍约定 v1。 */
	static void wholeChain(Minecraft minecraft, String loader, Typing player) throws Exception {
		check(player.type("wtf 还没连上"), "没连上也不发给服务器");
		try (ServerSocket server = new ServerSocket(Integer.parseInt(System.getenv("WTFML_BRIDGE_PORT")), 5, InetAddress.getByAddress(new byte[] {127, 0, 0, 1}))) {
			server.setSoTimeout(15000);
			Companion.tick(minecraft);
			try (Launcher launcher = new Launcher(server)) {
				JsonObject hello = launcher.read("hello");
				System.out.println(hello);
				check(hello.get("token").getAsString().equals(System.getenv("WTFML_BRIDGE_TOKEN")) && hello.get("protocol").getAsInt() == 1, hello);
				check(hello.get("loader").getAsString().equals(loader) && hello.get("minecraft").getAsString().equals(System.getProperty("companion.minecraft")), hello);
				check(hello.getAsJsonObject("keys").toString().equals("{\"ask\":\"`\",\"prev\":\",\",\"next\":\".\",\"explain\":\";\"}"), hello);

				launcher.write("{\"type\":\"welcome\",\"protocol\":1}");
				JsonObject items = launcher.query("\"name\":\"items\",\"args\":{\"text\":\"活塞\"}");
				check(items.getAsJsonObject("data").getAsJsonArray("items").get(0).getAsJsonObject().get("id").getAsString().equals("minecraft:piston"), items);
				JsonObject context = launcher.query("\"name\":\"context\"");
				check(context.getAsJsonObject("data").getAsJsonArray("mods").toString().contains("wtfml_companion") && context.toString().contains("\"language\":\"zh_cn\""), context);
				check(!launcher.query("\"name\":\"recipes\",\"args\":{\"item\":\"minecraft:piston\"}").get("ok").getAsBoolean(), "没进世界时报错");
				check(launcher.query("\"name\":\"recipes\",\"args\":{\"item\":\"没有的 物品\"}").get("error").getAsString().contains("没有这个物品"), "物品不存在时报错");

				check(player.type("wtf 活塞怎么做"), "拦下自己的命令");
				check(launcher.read("ask").get("text").getAsString().equals("活塞怎么做"), "问题原样送到");
				check(player.type("wtf"), "空问题也拦下");
				check(!player.type("wtfoo x"), "别的命令照常放行");

				minecraft.player = bare(LocalPlayer.class); // 按键只在世界里生效
				set(KeyMapping.class, Companion.KEYS.get(2), "clickCount", 1); // 真的按键要问窗口，这里直接记一次按下
				Companion.tick(minecraft);
				check(launcher.read("action").get("action").getAsString().equals("next"), "按键上报");
				Companion.KEYS.get(2).setKey(InputConstants.Type.KEYSYM.getOrCreate(InputConstants.KEY_MINUS));
				Companion.tick(minecraft);
				check(launcher.read("keys").getAsJsonObject("keys").get("next").getAsString().equals("-"), "改键后上报新键名");
				minecraft.player = null;
			}
			try (Launcher again = new Launcher(server)) {
				check(again.read("hello").getAsJsonObject("keys").get("next").getAsString().equals("-"), "断线后自己连回来，带着新键名");
			}
		}
	}

	/** 没有环境变量：按键没进总表。 */
	static void nothingRegistered() throws Exception {
		Field all = KeyMapping.class.getDeclaredField("ALL");
		all.setAccessible(true);
		check(!all.get(null).toString().contains("wtfml") && ((Map<?, ?>) all.get(null)).keySet().stream().noneMatch(name -> name.toString().contains("wtfml")), "按键不该登记");
	}
}
