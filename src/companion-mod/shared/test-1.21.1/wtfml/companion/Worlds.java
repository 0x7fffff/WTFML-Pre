package wtfml.companion;

import com.google.gson.JsonArray;
import io.netty.buffer.Unpooled;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.function.BiFunction;
import net.minecraft.client.KeyMapping;
import net.minecraft.commands.Commands;
import net.minecraft.network.RegistryFriendlyByteBuf;
import net.minecraft.network.protocol.game.ClientboundUpdateRecipesPacket;
import net.minecraft.server.WorldLoader;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.repository.*;
import net.minecraft.world.item.crafting.RecipeManager;
import net.minecraft.world.level.WorldDataConfiguration;
import net.minecraft.world.level.storage.LevelStorageSource;

/** 和打开存档走同一套加载流程，再像服务器那样把配方编码、由客户端解码，查的是客户端那一份。 */
final class Worlds {
	static KeyMapping vanillaKey() {
		return new KeyMapping("key.wtftest", 32, "key.categories.movement");
	}

	static BiFunction<String, Boolean, JsonArray> load(boolean edited) throws Exception {
		Path packs = Files.createTempDirectory("datapacks");
		if (edited) {
			Path recipe = Files.createDirectories(packs.resolve("edited/data/minecraft/recipe")).resolve("piston.json");
			Files.writeString(packs.resolve("edited/pack.mcmeta"), "{\"pack\":{\"description\":\"edited\",\"pack_format\":48}}");
			Files.writeString(recipe, "{\"type\":\"minecraft:crafting_shapeless\",\"ingredients\":[{\"tag\":\"minecraft:planks\"},{\"item\":\"minecraft:diamond\"}],\"result\":{\"id\":\"minecraft:piston\",\"count\":3}}");
		}
		var validator = LevelStorageSource.parseValidator(packs.resolve("none"));
		PackRepository repository = new PackRepository(new ServerPacksSource(validator), new FolderRepositorySource(packs, PackType.SERVER_DATA, PackSource.WORLD, validator));
		var config = new WorldLoader.InitConfig(new WorldLoader.PackConfig(repository, WorldDataConfiguration.DEFAULT, false, true), Commands.CommandSelection.INTEGRATED, 2);
		return WorldLoader.<Object, BiFunction<String, Boolean, JsonArray>>load(config, data -> new WorldLoader.DataLoadOutput<>(null, data.datapackDimensions()), (resources, managers, registries, cookie) -> {
			resources.close();
			var access = registries.compositeAccess();
			RegistryFriendlyByteBuf wire = new RegistryFriendlyByteBuf(Unpooled.buffer(), access);
			ClientboundUpdateRecipesPacket.STREAM_CODEC.encode(wire, new ClientboundUpdateRecipesPacket(managers.getRecipeManager().getRecipes()));
			RecipeManager client = new RecipeManager(access);
			client.replaceRecipes(ClientboundUpdateRecipesPacket.STREAM_CODEC.decode(wire).getRecipes());
			Checks.check(client.getRecipes().size() == managers.getRecipeManager().getRecipes().size() && client.getRecipes().size() > 1000, "多人也能拿全");
			return (item, use) -> {
				JsonArray found = new JsonArray();
				Version.addRecipes(client, Version.item(item), use, 100, access, found);
				return found;
			};
		}, Runnable::run, Runnable::run).join();
	}
}
