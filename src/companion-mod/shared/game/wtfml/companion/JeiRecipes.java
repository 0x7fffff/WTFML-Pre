package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Set;
import mezz.jei.api.constants.VanillaTypes;
import mezz.jei.api.gui.IRecipeLayoutDrawable;
import mezz.jei.api.gui.ingredient.IRecipeSlotView;
import mezz.jei.api.recipe.IFocusFactory;
import mezz.jei.api.recipe.IFocusGroup;
import mezz.jei.api.recipe.RecipeIngredientRole;
import mezz.jei.api.recipe.category.IRecipeCategory;
import mezz.jei.api.runtime.IJeiRuntime;
import net.minecraft.world.item.ItemStack;

/** 从 JEI 取配方，模组机器也能按「材料、产物、工作站」取出来。只有 JEI 在时才会走到这里。 */
final class JeiRecipes {
	static void add(IJeiRuntime runtime, ItemStack stack, boolean use, int limit, JsonArray found) {
		Set<String> known = new HashSet<>();
		for (JsonElement recipe : found) if (recipe.getAsJsonObject().has("id")) known.add(recipe.getAsJsonObject().get("id").getAsString());
		IFocusFactory factory = runtime.getJeiHelpers().getFocusFactory();
		IFocusGroup focus = factory.createFocusGroup(List.of(factory.createFocus(use ? RecipeIngredientRole.INPUT : RecipeIngredientRole.OUTPUT, VanillaTypes.ITEM_STACK, stack)));
		runtime.getRecipeManager().createRecipeCategoryLookup().limitFocus(focus.getAllFocuses()).get().forEach(category -> {
			// JEI 的铁砧页是修理和附魔，产物就是材料里的那一件，不算「怎么做出它」
			if (!use && category.getRecipeType().getUid().toString().equals("minecraft:anvil")) return;
			try {
				addCategory(runtime, category, factory, focus, limit, known, found);
			} catch (RuntimeException e) {
				Companion.LOG.warn("这一类配方取不出来：{}", category.getRecipeType().getUid(), e); // 多半是那个模组自己的问题，别连累其他配方
			}
		});
	}

	private static <T> void addCategory(IJeiRuntime runtime, IRecipeCategory<T> category, IFocusFactory factory, IFocusGroup focus, int limit, Set<String> known, JsonArray found) {
		Iterator<T> recipes = runtime.getRecipeManager().createRecipeLookup(category.getRecipeType()).limitFocus(focus.getAllFocuses()).get().iterator();
		while (found.size() < limit && recipes.hasNext()) {
			T recipe = recipes.next();
			String id = JeiSource.id(category, recipe);
			if (id != null && !known.add(id)) continue;
			// 排版时不带焦点，否则 JEI 会把可选材料缩成查的那一种
			runtime.getRecipeManager().createRecipeLayoutDrawable(category, recipe, factory.getEmptyFocusGroup())
					.ifPresent(layout -> found.add(describe(category, id, layout)));
		}
	}

	private static JsonObject describe(IRecipeCategory<?> category, String id, IRecipeLayoutDrawable<?> layout) {
		JsonObject json = new JsonObject();
		String type = category.getRecipeType().getUid().toString();
		json.addProperty("type", type);
		if (id != null) json.addProperty("id", id);
		json.addProperty("station", category.getTitle().getString());
		json.addProperty("source", "jei");
		JsonArray slots = new JsonArray();
		JsonArray results = new JsonArray();
		for (IRecipeSlotView slot : layout.getRecipeSlotsView().getSlotViews()) {
			// 空格子也留位，否则摆放位置会错；流体之类不是物品的写成文字
			JsonArray choices = GameData.choices(slot.getItemStacks().toList());
			if (choices.size() == 0) slot.getAllIngredients().limit(GameData.MAX_CHOICES).forEach(other -> {
				JsonObject text = new JsonObject();
				text.addProperty("name", String.valueOf(other.getIngredient()));
				choices.add(text);
			});
			if (slot.getRole() == RecipeIngredientRole.INPUT) slots.add(choices);
			else if (slot.getRole() == RecipeIngredientRole.OUTPUT) results.add(choices);
		}
		if (type.equals("minecraft:crafting") && slots.size() == 9) { // JEI 的合成页总是画满 3×3
			json.addProperty("width", 3);
			json.addProperty("height", 3);
		}
		json.add("slots", slots);
		if (results.size() > 0 && results.get(0).getAsJsonArray().size() > 0) json.add("result", results.get(0).getAsJsonArray().get(0));
		if (results.size() > 1) json.add("results", results);
		return json;
	}
}
