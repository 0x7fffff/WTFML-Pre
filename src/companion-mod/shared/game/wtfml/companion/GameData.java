package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CompletableFuture;
import net.minecraft.client.Minecraft;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.client.resources.language.ClientLanguage;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.locale.Language;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;

/** 从运行中的游戏取数，都在客户端主线程上调用。各版本写法不同的部分在 Version，各加载器不同的在 Loader。 */
final class GameData {
	/** 一格最多列几种可选物品，标签很大时不全列。 */
	static final int MAX_CHOICES = 16;

	/** 装了 JEI 时由 JeiSource 填上。 */
	interface RecipeSource {
		/** 往 found 里补配方，已经有的 id 跳过，到 limit 为止。 */
		void add(ItemStack stack, boolean use, int limit, JsonArray found);
	}

	static RecipeSource jei;
	private static ClientLanguage chinese;
	private static Language chineseFor;

	static void addVersions(JsonObject json) {
		json.addProperty("minecraft", Version.minecraft());
		Loader.addVersions(json);
	}

	/** 随提问一起发的现场。 */
	static JsonObject scene() {
		LocalPlayer player = Minecraft.getInstance().player;
		JsonObject scene = new JsonObject();
		if (player == null) return scene;
		scene.addProperty("dimension", Version.dimension(player));
		if (!player.getMainHandItem().isEmpty()) scene.add("heldItem", item(player.getMainHandItem(), true));
		if (!player.getOffhandItem().isEmpty()) scene.add("offhandItem", item(player.getOffhandItem(), true));
		return scene;
	}

	static JsonObject context() {
		Minecraft minecraft = Minecraft.getInstance();
		JsonObject context = scene();
		addVersions(context);
		context.addProperty("multiplayer", minecraft.level != null && minecraft.getSingleplayerServer() == null);
		context.addProperty("language", minecraft.getLanguageManager().getSelected());
		context.addProperty("jei", jei != null);
		context.add("mods", Loader.mods());
		return context;
	}

	static JsonObject mod(String id, String version, String name) {
		JsonObject mod = new JsonObject();
		mod.addProperty("id", id);
		mod.addProperty("version", version);
		mod.addProperty("name", name);
		return mod;
	}

	/** name 是玩家屏幕上看到的名字；游戏不是中文时另附中文名 zh。 */
	static JsonObject item(ItemStack stack, boolean count) {
		JsonObject json = new JsonObject();
		json.addProperty("id", id(stack.getItem()));
		String name = stack.getHoverName().getString();
		json.addProperty("name", name);
		String zh = chineseName(stack.getItem());
		// 比的是物品本名：药水、改过名的物品屏幕上另有名字，中文游戏里不用再附
		if (!zh.equals(Language.getInstance().getOrDefault(stack.getItem().getDescriptionId()))) json.addProperty("zh", zh);
		if (count) json.addProperty("count", stack.getCount());
		return json;
	}

	static String id(Item item) {
		return BuiltInRegistries.ITEM.getKey(item).toString();
	}

	static String chineseName(Item item) {
		// 游戏每次重载资源都会换上新的 Language，换了就说明资源包可能变过，中文名表跟着重读
		if (chineseFor != Language.getInstance()) {
			chinese = ClientLanguage.loadFrom(Minecraft.getInstance().getResourceManager(), List.of("en_us", "zh_cn"), false);
			chineseFor = Language.getInstance();
		}
		return chinese.getOrDefault(item.getDescriptionId());
	}

	/** 按中文名、屏幕上的名字或 id 找物品，完全相同的排前面。 */
	static JsonObject items(String text, int limit) {
		String wanted = text.toLowerCase(Locale.ROOT);
		List<ItemStack> exact = new ArrayList<>();
		List<ItemStack> partial = new ArrayList<>();
		for (Item item : BuiltInRegistries.ITEM) {
			ItemStack stack = item.getDefaultInstance();
			List<String> names = List.of(chineseName(item).toLowerCase(Locale.ROOT), stack.getHoverName().getString().toLowerCase(Locale.ROOT), id(item));
			if (names.contains(wanted)) exact.add(stack);
			else if (names.stream().anyMatch(name -> name.contains(wanted))) partial.add(stack);
		}
		exact.addAll(partial);
		JsonArray items = new JsonArray();
		exact.stream().limit(limit).forEach(stack -> items.add(item(stack, false)));
		JsonObject result = new JsonObject();
		result.add("items", items);
		return result;
	}

	/** use 为 false 查怎么做出它，为 true 查它能用来做什么。 */
	static CompletableFuture<JsonObject> recipes(String id, boolean use, int limit) {
		Item item = Version.item(id);
		if (item == null) throw new IllegalArgumentException("没有这个物品：" + id);
		if (Minecraft.getInstance().level == null) throw new IllegalStateException("还没有进入世界");
		JsonArray found = new JsonArray();
		boolean complete = Version.addRecipes(Minecraft.getInstance(), item, use, limit, found);
		addFromJei(item, use, limit, found);
		JsonObject result = new JsonObject();
		result.add("recipes", found);
		result.addProperty("complete", complete);
		// 做法有了就不混默认配方，服务器可能改过；用途只给了已解锁的几条，总要补
		if (complete || found.size() >= limit || !use && found.size() > 0) return CompletableFuture.completedFuture(result);
		return Version.addDefaults(Minecraft.getInstance(), item, use, limit, found).thenApply(done -> result);
	}

	static void addFromJei(Item item, boolean use, int limit, JsonArray found) {
		if (jei == null) return;
		try {
			jei.add(item.getDefaultInstance(), use, limit, found);
		} catch (LinkageError e) {
			Companion.LOG.warn("这个版本的 JEI 接口对不上，当作没有 JEI", e);
			jei = null;
		}
	}

	static JsonArray choices(List<ItemStack> stacks) {
		JsonArray choices = new JsonArray();
		stacks.stream().filter(stack -> !stack.isEmpty()).limit(MAX_CHOICES).forEach(stack -> choices.add(item(stack, stack.getCount() > 1)));
		return choices;
	}

	/** 没有格子信息的模组配方：原始 JSON 里材料或产物一侧提到了这个物品，就整份交出去。 */
	static JsonObject raw(JsonElement body, Item item, boolean use) {
		if (!(body instanceof JsonObject recipe)) return null;
		for (var field : recipe.entrySet()) {
			boolean output = field.getKey().startsWith("result") || field.getKey().startsWith("output");
			if (output == use || !field.getValue().toString().contains('"' + id(item) + '"')) continue;
			JsonObject json = new JsonObject();
			json.add("type", recipe.get("type"));
			json.add("raw", recipe);
			return json;
		}
		return null;
	}
}
