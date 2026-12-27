package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import net.fabricmc.loader.api.FabricLoader;
import net.fabricmc.loader.api.ModContainer;

/** 向 Fabric Loader 问版本和模组清单。 */
final class Loader {
	static void addVersions(JsonObject json) {
		json.addProperty("mod", version("wtfml_companion"));
		json.addProperty("loader", "fabric");
		json.addProperty("loaderVersion", version("fabricloader"));
	}

	private static String version(String id) {
		return FabricLoader.getInstance().getModContainer(id).orElseThrow().getMetadata().getVersion().getFriendlyString();
	}

	static JsonArray mods() {
		JsonArray mods = new JsonArray();
		for (ModContainer mod : FabricLoader.getInstance().getAllMods()) {
			if (mod.getContainingMod().isPresent()) continue; // 嵌在别的模组里的库，不列
			mods.add(GameData.mod(mod.getMetadata().getId(), mod.getMetadata().getVersion().getFriendlyString(), mod.getMetadata().getName()));
		}
		return mods;
	}
}
