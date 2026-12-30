package wtfml.companion;

import com.google.gson.JsonObject;
import com.mojang.serialization.JsonOps;
import net.minecraft.core.RegistryAccess;
import net.minecraft.resources.RegistryOps;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.crafting.Recipe;
import net.minecraft.world.item.crafting.RecipeHolder;

/** 1.21.1：配方外面包了一层 RecipeHolder。 */
final class Entries {
	static Recipe<?> recipe(RecipeHolder<?> entry) {
		return entry.value();
	}

	static String id(RecipeHolder<?> entry) {
		return entry.id().toString();
	}

	static JsonObject raw(Recipe<?> recipe, Item item, boolean use, RegistryAccess registries) {
		return Recipe.CODEC.encodeStart(RegistryOps.create(JsonOps.INSTANCE, registries), recipe).result()
				.map(body -> GameData.raw(body, item, use)).orElse(null);
	}
}
