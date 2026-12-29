package wtfml.companion;

import com.google.gson.JsonArray;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.function.BiFunction;
import net.minecraft.client.KeyMapping;
import net.minecraft.commands.Commands;
import net.minecraft.core.RegistryAccess;
import net.minecraft.server.WorldLoader;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.repository.*;
import net.minecraft.server.permissions.PermissionSet;
import net.minecraft.util.context.ContextMap;
import net.minecraft.world.item.crafting.display.SlotDisplayContext;
import net.minecraft.world.level.WorldDataConfiguration;
import net.minecraft.world.level.storage.LevelStorageSource;

/** 和打开单人存档走同一套加载流程。 */
final class Worlds {
	/** 最近一次加载出来的注册表。 */
	static RegistryAccess registries;

	static KeyMapping vanillaKey() {
		return new KeyMapping("key.wtftest", 32, KeyMapping.Category.MOVEMENT);
	}

	static BiFunction<String, Boolean, JsonArray> load(boolean edited) throws Exception {
		Path packs = Files.createTempDirectory("datapacks");
		if (edited) {
			Path recipe = Files.createDirectories(packs.resolve("edited/data/minecraft/recipe")).resolve("piston.json");
			Files.writeString(packs.resolve("edited/pack.mcmeta"), "{\"pack\":{\"description\":\"edited\",\"min_format\":82,\"max_format\":9999}}");
			Files.writeString(recipe, "{\"type\":\"minecraft:crafting_shapeless\",\"ingredients\":[\"#minecraft:planks\",\"minecraft:diamond\"],\"result\":{\"id\":\"minecraft:piston\",\"count\":3}}");
		}
		var validator = LevelStorageSource.parseValidator(packs.resolve("none"));
		PackRepository repository = new PackRepository(new ServerPacksSource(validator), new FolderRepositorySource(packs, PackType.SERVER_DATA, PackSource.WORLD, validator));
		var config = new WorldLoader.InitConfig(new WorldLoader.PackConfig(repository, WorldDataConfiguration.DEFAULT, false, true), Commands.CommandSelection.INTEGRATED, PermissionSet.ALL_PERMISSIONS);
		return WorldLoader.<Object, BiFunction<String, Boolean, JsonArray>>load(config, data -> new WorldLoader.DataLoadOutput<>(null, data.datapackDimensions()), (resources, managers, layers, cookie) -> {
			resources.close();
			var access = layers.compositeAccess();
			registries = access;
			ContextMap context = new ContextMap.Builder().withParameter(SlotDisplayContext.REGISTRIES, access).create(SlotDisplayContext.CONTEXT);
			return (item, use) -> {
				JsonArray found = new JsonArray();
				Version.addRecipes(managers.getRecipeManager().getRecipes(), Version.item(item), use, 100, access, context, found);
				return found;
			};
		}, Runnable::run, Runnable::run).join();
	}
}
