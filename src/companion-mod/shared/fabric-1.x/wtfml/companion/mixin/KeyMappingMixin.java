package wtfml.companion.mixin;

import java.util.Map;
import net.minecraft.client.KeyMapping;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import wtfml.companion.Link;

@Mixin(KeyMapping.class)
abstract class KeyMappingMixin {
	@Shadow @Final private static Map<String, Integer> CATEGORY_SORT_ORDER;

	/** 分组不在这张表里，打开按键设置时排序会空指针崩溃。 */
	@Inject(method = "<clinit>", at = @At("TAIL"))
	private static void wtfml$addCategory(CallbackInfo ci) {
		if (Link.enabled()) CATEGORY_SORT_ORDER.put("key.category.wtfml_companion.main", CATEGORY_SORT_ORDER.size() + 1);
	}
}
