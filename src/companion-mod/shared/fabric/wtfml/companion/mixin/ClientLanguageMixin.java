package wtfml.companion.mixin;

import java.io.IOException;
import java.io.InputStream;
import java.util.List;
import java.util.Map;
import net.minecraft.client.resources.language.ClientLanguage;
import net.minecraft.locale.Language;
import net.minecraft.server.packs.resources.ResourceManager;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.ModifyVariable;
import wtfml.companion.Link;

/** 模组自带的资源包要 Fabric API 才会加载，我们不依赖它，文字直接放进语言表。放在最前面，资源包仍可改写。 */
@Mixin(ClientLanguage.class)
abstract class ClientLanguageMixin {
	@ModifyVariable(method = "loadFrom", at = @At("STORE"), ordinal = 0)
	private static Map<String, String> wtfml$addTexts(Map<String, String> translations, ResourceManager manager, List<String> languages, boolean rightToLeft) throws IOException {
		if (Link.enabled()) for (String language : languages) {
			try (InputStream texts = Link.class.getResourceAsStream("/assets/wtfml_companion/lang/" + language + ".json")) {
				if (texts != null) Language.loadFromJson(texts, translations::put);
			}
		}
		return translations;
	}
}
