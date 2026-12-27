package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import com.mojang.serialization.JsonOps;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Optional;
import java.util.Set;
import java.util.TreeMap;
import java.util.concurrent.CompletableFuture;
import net.minecraft.SharedConstants;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.ChatScreen;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.core.HolderLookup;
import net.minecraft.core.RegistryAccess;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.core.registries.Registries;
import net.minecraft.network.chat.Component;
import net.minecraft.resources.Identifier;
import net.minecraft.resources.RegistryOps;
import net.minecraft.resources.ResourceKey;
import net.minecraft.server.packs.PackLocationInfo;
import net.minecraft.server.packs.PackResources;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.PathPackResources;
import net.minecraft.server.packs.repository.PackSource;
import net.minecraft.server.packs.resources.MultiPackResourceManager;
import net.minecraft.server.packs.resources.SimpleJsonResourceReloadListener;
import net.minecraft.util.Util;
import net.minecraft.util.context.ContextMap;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.crafting.Recipe;
import net.minecraft.world.item.crafting.RecipeHolder;
import net.minecraft.world.item.crafting.display.*;
import wtfml.companion.mixin.ClientRecipeBookAccessor;

/** 26.2：配方自带展示数据；多人服务器只把已解锁的配方发给客户端。 */
final class Version {
	private static final KeyMapping.Category CATEGORY = KeyMapping.Category.register(Identifier.fromNamespaceAndPath("wtfml_companion", "main"));
	private static RegistryAccess defaultsFor;
	private static CompletableFuture<List<RecipeHolder<?>>> defaults;

	static KeyMapping key(String name, int code) {
		return new KeyMapping("key.wtfml_companion." + name, code, CATEGORY);
	}

	static String minecraft() {
		return SharedConstants.getCurrentVersion().id();
	}

	static boolean playing(Minecraft minecraft) {
		return minecraft.player != null && minecraft.gui.screen() == null;
	}

	static void openChat(Minecraft minecraft, String text) {
		minecraft.gui.setScreen(new ChatScreen(text, false));
	}

	static String dimension(LocalPlayer player) {
		return player.level().dimension().identifier().toString();
	}

	static Item item(String id) {
		Identifier key = Identifier.tryParse(id);
		return key == null ? null : BuiltInRegistries.ITEM.getOptional(key).orElse(null);
	}

	/** 返回拿到的是不是全部配方。 */
	static boolean addRecipes(Minecraft minecraft, Item item, boolean use, int limit, JsonArray found) {
		ContextMap context = SlotDisplayContext.fromLevel(minecraft.level);
		if (minecraft.getSingleplayerServer() != null) {
			addRecipes(minecraft.getSingleplayerServer().getRecipeManager().getRecipes(), item, use, limit, minecraft.level.registryAccess(), context, found);
			return true;
		}
		for (RecipeDisplayEntry entry : ((ClientRecipeBookAccessor) minecraft.player.getRecipeBook()).getKnown().values()) {
			if (found.size() < limit && matches(entry.display(), item, use, context)) found.add(describe(entry.display(), context));
		}
		return false;
	}

	/** 从游戏和模组自带的数据里补配方，接在已有的后面，产物已经有了的跳过。要解析一千多个文件，放后台线程；每次连服读一次。 */
	static CompletableFuture<Void> addDefaults(Minecraft minecraft, Item item, boolean use, int limit, JsonArray found) {
		RegistryAccess registries = minecraft.level.registryAccess(); // 换服、换世界会换一份，换维度不会
		ContextMap context = SlotDisplayContext.fromLevel(minecraft.level);
		if (defaultsFor != registries) {
			defaultsFor = registries;
			defaults = CompletableFuture.supplyAsync(() -> loadDefaults(registries), Util.backgroundExecutor());
		}
		return defaults.thenAcceptAsync(recipes -> {
			// 服务器发来的配方没有 id，只能比产物。只和它们比，默认配方里熔炉、高炉出同一样东西的都留着
			Set<String> known = new HashSet<>();
			found.forEach(recipe -> known.add(product(recipe.getAsJsonObject())));
			JsonArray extra = new JsonArray();
			addRecipes(recipes, item, use, Integer.MAX_VALUE, registries, context, extra);
			for (var recipe : extra) {
				String product = product(recipe.getAsJsonObject());
				if (found.size() >= limit) return;
				if (product != null && known.contains(product)) continue;
				recipe.getAsJsonObject().addProperty("source", "default");
				found.add(recipe);
			}
		}, minecraft);
	}

	private static String product(JsonObject recipe) {
		return recipe.has("result") ? recipe.getAsJsonObject("result").get("id").getAsString() : null;
	}

	private static List<RecipeHolder<?>> loadDefaults(RegistryAccess registries) {
		long start = System.nanoTime();
		List<PackResources> packs = Loader.roots().stream()
				.<PackResources>map(root -> new PathPackResources(new PackLocationInfo(root.toString(), Component.empty(), PackSource.BUILT_IN, Optional.empty()), root)).toList();
		Map<Identifier, Recipe<?>> recipes = new TreeMap<>();
		SimpleJsonResourceReloadListener.scanDirectory(new MultiPackResourceManager(PackType.SERVER_DATA, packs), Registries.RECIPE, registries.createSerializationContext(JsonOps.INSTANCE), Recipe.CODEC, recipes);
		Companion.LOG.info("读了 {} 份默认配方，用时 {} 毫秒", recipes.size(), (System.nanoTime() - start) / 1000000);
		return recipes.entrySet().stream().<RecipeHolder<?>>map(entry -> new RecipeHolder<>(ResourceKey.create(Registries.RECIPE, entry.getKey()), entry.getValue())).toList();
	}

	static void addRecipes(Iterable<RecipeHolder<?>> recipes, Item item, boolean use, int limit, HolderLookup.Provider registries, ContextMap context, JsonArray found) {
		for (RecipeHolder<?> holder : recipes) {
			if (found.size() >= limit) return;
			JsonObject json = null;
			if (!holder.value().display().isEmpty()) {
				for (RecipeDisplay display : holder.value().display()) {
					if (json == null && matches(display, item, use, context)) json = describe(display, context);
				}
			} else if (GameData.jei == null) {
				// 模组自己的机器配方多半没有展示数据。有 JEI 时由它给出格子；没有就把原始 JSON 交出去
				json = Recipe.CODEC.encodeStart(RegistryOps.create(JsonOps.INSTANCE, registries), holder.value()).result()
						.map(body -> GameData.raw(body, item, use)).orElse(null);
			}
			if (json == null) continue;
			json.addProperty("id", holder.id().identifier().toString());
			found.add(json);
		}
	}

	private static boolean matches(RecipeDisplay display, Item item, boolean use, ContextMap context) {
		// 盔甲纹饰的产物只是一件示意盔甲，不算「怎么做出它」。用途也只算给模板：每种纹饰一份，会把红石、铁锭真正的用途挤到 limit 外
		if (display.result() instanceof SlotDisplay.SmithingTrimDemoSlotDisplay && display instanceof SmithingRecipeDisplay trim)
			return use && trim.template().resolveForStacks(context).stream().anyMatch(stack -> stack.is(item));
		return (use ? inputs(display) : List.of(display.result())).stream()
				.anyMatch(slot -> slot.resolveForStacks(context).stream().anyMatch(stack -> stack.is(item)));
	}

	private static List<SlotDisplay> inputs(RecipeDisplay display) {
		return switch (display) {
			case ShapedCraftingRecipeDisplay shaped -> shaped.ingredients();
			case ShapelessCraftingRecipeDisplay shapeless -> shapeless.ingredients();
			case FurnaceRecipeDisplay furnace -> List.of(furnace.ingredient());
			case StonecutterRecipeDisplay cutter -> List.of(cutter.input());
			case SmithingRecipeDisplay smithing -> List.of(smithing.template(), smithing.base(), smithing.addition());
			default -> List.of();
		};
	}

	private static JsonObject describe(RecipeDisplay display, ContextMap context) {
		JsonObject json = new JsonObject();
		json.addProperty("type", String.valueOf(BuiltInRegistries.RECIPE_DISPLAY.getKey(display.type())));
		if (display instanceof ShapedCraftingRecipeDisplay shaped) {
			json.addProperty("width", shaped.width());
			json.addProperty("height", shaped.height());
		}
		JsonArray slots = new JsonArray();
		for (SlotDisplay slot : inputs(display)) slots.add(GameData.choices(slot.resolveForStacks(context)));
		json.add("slots", slots);
		ItemStack result = display.result().resolveForFirstStack(context);
		if (!result.isEmpty()) json.add("result", GameData.item(result, true));
		ItemStack station = display.craftingStation().resolveForFirstStack(context);
		if (!station.isEmpty()) json.addProperty("station", station.getHoverName().getString());
		return json;
	}
}
