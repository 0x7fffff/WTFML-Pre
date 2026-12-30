package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import java.util.function.Predicate;
import net.minecraft.SharedConstants;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.ChatScreen;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.core.RegistryAccess;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.crafting.*;

/** 1.20.1 与 1.21.1：服务器会把全部配方同步给客户端，单人和多人走同一条路。两者只差配方外面那层包装，见 Entries。 */
final class Version {
	static KeyMapping key(String name, int code) {
		return new KeyMapping("key.wtfml_companion." + name, code, "key.category.wtfml_companion.main");
	}

	static String minecraft() {
		return SharedConstants.getCurrentVersion().getName();
	}

	static boolean playing(Minecraft minecraft) {
		return minecraft.player != null && minecraft.screen == null;
	}

	static void openChat(Minecraft minecraft, String text) {
		minecraft.setScreen(new ChatScreen(text));
	}

	static String dimension(LocalPlayer player) {
		return player.level().dimension().location().toString();
	}

	static Item item(String id) {
		ResourceLocation key = ResourceLocation.tryParse(id);
		return key == null ? null : BuiltInRegistries.ITEM.getOptional(key).orElse(null);
	}

	/** 返回拿到的是不是全部配方。隔着版本转换插件连服时，服务器可能一条都不发。 */
	static boolean addRecipes(Minecraft minecraft, Item item, boolean use, int limit, JsonArray found) {
		RecipeManager recipes = minecraft.level.getRecipeManager();
		addRecipes(recipes, item, use, limit, minecraft.level.registryAccess(), found);
		return !recipes.getRecipes().isEmpty();
	}

	/** 服务器会同步全部配方，不用补。 */
	static CompletableFuture<Void> addDefaults(Minecraft minecraft, Item item, boolean use, int limit, JsonArray found) {
		return CompletableFuture.completedFuture(null);
	}

	static void addRecipes(RecipeManager recipes, Item item, boolean use, int limit, RegistryAccess registries, JsonArray found) {
		ItemStack wanted = item.getDefaultInstance();
		for (var entry : recipes.getRecipes()) {
			if (found.size() >= limit) return;
			Recipe<?> recipe = Entries.recipe(entry);
			try {
				JsonObject json = describe(recipe, wanted, use, registries);
				if (json == null) continue;
				json.addProperty("id", Entries.id(entry));
				found.add(json);
			} catch (RuntimeException e) {
				Companion.LOG.warn("这份配方取不出来：{}", Entries.id(entry), e); // 有的模组配方不守规矩，别连累其他配方
			}
		}
	}

	/** 和要找的物品无关时返回 null。 */
	private static JsonObject describe(Recipe<?> recipe, ItemStack wanted, boolean use, RegistryAccess registries) {
		boolean vanilla = BuiltInRegistries.RECIPE_TYPE.getKey(recipe.getType()).getNamespace().equals("minecraft");
		if (!vanilla && GameData.jei != null) return null; // 模组机器的配方由 JEI 给出格子
		ItemStack result = recipe.getResultItem(registries);
		boolean smithing = recipe instanceof SmithingRecipe;
		if (result.isEmpty() || !smithing && recipe.getIngredients().isEmpty()) return vanilla ? null : Entries.raw(recipe, wanted.getItem(), use, registries);
		if (!(use ? uses(recipe, wanted) : makes(recipe, result, wanted))) return null;

		JsonObject json = new JsonObject();
		json.addProperty("type", String.valueOf(BuiltInRegistries.RECIPE_SERIALIZER.getKey(recipe.getSerializer())));
		if (recipe instanceof ShapedRecipe shaped) {
			json.addProperty("width", shaped.getWidth());
			json.addProperty("height", shaped.getHeight());
		}
		JsonArray slots = new JsonArray();
		if (recipe instanceof SmithingRecipe table) {
			slots.add(allItems(table::isTemplateIngredient));
			slots.add(allItems(table::isBaseIngredient));
			slots.add(allItems(table::isAdditionIngredient));
		} else {
			for (Ingredient ingredient : recipe.getIngredients()) slots.add(GameData.choices(List.of(ingredient.getItems())));
		}
		json.add("slots", slots);
		json.add("result", GameData.item(result, true));
		if (vanilla) json.addProperty("station", recipe.getToastSymbol().getHoverName().getString()); // 模组配方多半没填，默认会写成工作台
		return json;
	}

	private static boolean makes(Recipe<?> recipe, ItemStack result, ItemStack wanted) {
		// 盔甲纹饰的产物只是一件示意盔甲，不算「怎么做出它」
		return result.is(wanted.getItem()) && !(recipe instanceof SmithingTrimRecipe);
	}

	private static boolean uses(Recipe<?> recipe, ItemStack wanted) {
		// 盔甲纹饰只算模板的用途：每种纹饰一份，会把红石、铁锭真正的用途挤到 limit 外
		if (recipe instanceof SmithingTrimRecipe trim) return trim.isTemplateIngredient(wanted);
		if (recipe instanceof SmithingRecipe table) return table.isTemplateIngredient(wanted) || table.isBaseIngredient(wanted) || table.isAdditionIngredient(wanted);
		return recipe.getIngredients().stream().anyMatch(ingredient -> ingredient.test(wanted));
	}

	/** 锻造台的三格没有公开的材料列表，只能逐个物品问。 */
	private static JsonArray allItems(Predicate<ItemStack> accepts) {
		List<ItemStack> stacks = new ArrayList<>();
		for (Item item : BuiltInRegistries.ITEM) {
			if (stacks.size() < GameData.MAX_CHOICES && accepts.test(item.getDefaultInstance())) stacks.add(item.getDefaultInstance());
		}
		return GameData.choices(stacks);
	}
}
