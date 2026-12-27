package wtfml.companion;

import com.google.gson.JsonObject;
import net.minecraft.core.RegistryAccess;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.crafting.Recipe;

/** 1.20.1：配方自己带着 id。 */
final class Entries {
	static Recipe<?> recipe(Recipe<?> entry) {
		return entry;
	}

	static String id(Recipe<?> entry) {
		return entry.getId().toString();
	}

	/** 这个版本的配方转不回 JSON，没有格子信息又没装 JEI 时拿不到。 */
	static JsonObject raw(Recipe<?> recipe, Item item, boolean use, RegistryAccess registries) {
		return null;
	}
}
