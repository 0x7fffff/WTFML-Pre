package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import net.minecraftforge.fml.ModList;

/** 向 Forge 问版本和模组清单。 */
final class Loader {
	static void addVersions(JsonObject json) {
		json.addProperty("mod", version("wtfml_companion"));
		json.addProperty("loader", "forge");
		json.addProperty("loaderVersion", version("forge"));
	}

	private static String version(String id) {
		return ModList.get().getModContainerById(id).orElseThrow().getModInfo().getVersion().toString();
	}

	static JsonArray mods() {
		JsonArray mods = new JsonArray();
		ModList.get().getMods().forEach(mod -> mods.add(GameData.mod(mod.getModId(), mod.getVersion().toString(), mod.getDisplayName())));
		return mods;
	}
}
