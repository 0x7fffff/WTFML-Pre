package wtfml.companion;

import mezz.jei.api.IModPlugin;
import mezz.jei.api.JeiPlugin;
import mezz.jei.api.recipe.category.IRecipeCategory;
import mezz.jei.api.runtime.IJeiRuntime;
import net.minecraft.resources.Identifier;

/** 只由 JEI 加载，没装 JEI 时不会被碰到。 */
@JeiPlugin
public final class JeiSource implements IModPlugin {
	@Override
	public Identifier getPluginUid() {
		return Identifier.fromNamespaceAndPath("wtfml_companion", "source");
	}

	@Override
	public void onRuntimeAvailable(IJeiRuntime runtime) {
		GameData.jei = (stack, use, limit, found) -> JeiRecipes.add(runtime, stack, use, limit, found);
	}

	@Override
	public void onRuntimeUnavailable() {
		GameData.jei = null;
	}

	static <T> String id(IRecipeCategory<T> category, T recipe) {
		Identifier id = category.getIdentifier(recipe);
		return id == null ? null : id.toString();
	}
}
