package wtfml.companion;

import static org.junit.jupiter.api.Assertions.*;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Optional;
import java.util.OptionalInt;
import java.util.concurrent.TimeUnit;
import net.minecraft.SharedConstants;
import net.minecraft.client.ClientRecipeBook;
import net.minecraft.client.Minecraft;
import net.minecraft.client.multiplayer.ClientLevel;
import net.minecraft.client.multiplayer.ClientPacketListener;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.core.RegistryAccess;
import net.minecraft.server.Bootstrap;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.Items;
import net.minecraft.world.item.crafting.RecipeBookCategories;
import net.minecraft.world.item.crafting.display.*;
import net.minecraft.world.level.Level;
import org.junit.jupiter.api.*;
import org.junit.jupiter.api.condition.EnabledIfEnvironmentVariable;

/** 连着只发已解锁配方的服务器、没装 JEI。会碰到 Companion，所以只在带环境变量那趟跑。 */
@EnabledIfEnvironmentVariable(named = "WTFML_BRIDGE_PORT", matches = ".+")
class DefaultRecipesTest {
	private static Minecraft minecraft;

	@BeforeAll
	static void join() throws Exception {
		SharedConstants.tryDetectVersion();
		Bootstrap.bootStrap();
		minecraft = Checks.fakeClient();
		Worlds.load(false); // 物品标签和附加数据由它装好，相当于连服时收到的那份
		minecraft.level = level(Worlds.registries);
		minecraft.player = Checks.bare(LocalPlayer.class);
		Checks.set(LocalPlayer.class, minecraft.player, "recipeBook", new ClientRecipeBook());
	}

	@AfterAll
	static void leave() {
		minecraft.level = null;
		minecraft.player = null;
	}

	private static ClientLevel level(RegistryAccess registries) throws Exception {
		ClientLevel level = Checks.bare(ClientLevel.class);
		Checks.set(Level.class, level, "registryAccess", registries);
		Checks.set(ClientLevel.class, level, "connection", Checks.bare(ClientPacketListener.class));
		return level;
	}

	private static void unlock(int index, Item ingredient, Item result) {
		RecipeDisplay display = new ShapelessCraftingRecipeDisplay(List.of(new SlotDisplay.ItemSlotDisplay(ingredient)), new SlotDisplay.ItemSlotDisplay(result), new SlotDisplay.ItemSlotDisplay(Items.CRAFTING_TABLE));
		minecraft.player.getRecipeBook().add(new RecipeDisplayEntry(new RecipeDisplayId(index), display, OptionalInt.empty(), RecipeBookCategories.CRAFTING_MISC, Optional.empty()));
	}

	private static JsonArray query(String item, boolean use) throws Exception {
		return query(item, use, 100);
	}

	private static JsonArray query(String item, boolean use, int limit) throws Exception {
		var answer = GameData.recipes(item, use, limit);
		// 默认配方在后台读，读完回主线程作答
		if (!answer.isDone()) Checks.TASKS.poll(30, TimeUnit.SECONDS).run();
		JsonObject data = answer.getNow(null);
		assertFalse(data.get("complete").getAsBoolean());
		return data.getAsJsonArray("recipes");
	}

	@Test
	void 服务器没给的用默认配方补() throws Exception {
		unlock(1, Items.OAK_LOG, Items.OAK_PLANKS);
		JsonArray piston = query("minecraft:piston", false);
		assertEquals(1, piston.size(), piston::toString);
		JsonObject recipe = piston.get(0).getAsJsonObject();
		assertEquals("default", recipe.get("source").getAsString());
		assertEquals("minecraft:piston", recipe.get("id").getAsString());
		assertEquals(9, recipe.getAsJsonArray("slots").size());
		assertTrue(recipe.getAsJsonArray("slots").get(0).toString().contains("oak_planks"), recipe::toString); // 标签取自服务器发来的那份

		JsonArray redstone = query("minecraft:redstone", true);
		assertTrue(redstone.toString().contains("minecraft:repeater"));
		redstone.forEach(use -> assertEquals("default", use.getAsJsonObject().get("source").getAsString()));
		assertEquals(0, query("minecraft:bedrock", false).size());

		// 服务器给了一份改过的活塞：只回它，不混默认配方
		unlock(2, Items.DIAMOND, Items.PISTON);
		JsonArray known = query("minecraft:piston", false);
		assertEquals(1, known.size(), known::toString);
		assertFalse(known.get(0).getAsJsonObject().has("source"));
		assertTrue(known.toString().contains("minecraft:diamond"));

		// 用途只给了已解锁的，其余照补：服务器的在前，同一产物不重复
		unlock(3, Items.REDSTONE, Items.REPEATER);
		JsonArray uses = query("minecraft:redstone", true);
		assertEquals(redstone.size(), uses.size(), uses::toString);
		List<String> products = new ArrayList<>();
		for (int i = 0; i < uses.size(); i++) {
			JsonObject each = uses.get(i).getAsJsonObject();
			assertEquals(i > 0, each.has("source"), each::toString);
			products.add(each.getAsJsonObject("result").get("id").getAsString());
		}
		assertEquals("minecraft:repeater", products.get(0));
		assertEquals(1, Collections.frequency(products, "minecraft:repeater"));
		assertTrue(products.contains("minecraft:piston"), products::toString);
		assertEquals(3, query("minecraft:redstone", true, 3).size());
		assertFalse(query("minecraft:redstone", true, 1).toString().contains("default"));
	}

	@Test
	void 换服重读_换维度不重读() throws Exception {
		query("minecraft:bedrock", false);
		Object first = cached();
		minecraft.level = level(Worlds.registries);
		query("minecraft:bedrock", false);
		assertSame(first, cached());
		minecraft.level = level(new RegistryAccess.ImmutableRegistryAccess(Worlds.registries.registries()));
		query("minecraft:bedrock", false);
		assertNotSame(first, cached());
	}

	private static Object cached() throws Exception {
		var field = Version.class.getDeclaredField("defaults");
		field.setAccessible(true);
		return field.get(null);
	}
}
