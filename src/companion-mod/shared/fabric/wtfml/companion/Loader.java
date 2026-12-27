package wtfml.companion;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import java.nio.file.Path;
import java.util.Comparator;
import java.util.List;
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

	/** 游戏和各模组自带文件的根目录，游戏排最前，模组改过的原版文件以模组为准。 */
	static List<Path> roots() {
		return FabricLoader.getInstance().getAllMods().stream()
				.sorted(Comparator.comparing(mod -> !mod.getMetadata().getId().equals("minecraft")))
				.flatMap(mod -> mod.getRootPaths().stream()).toList();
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
