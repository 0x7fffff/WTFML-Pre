package wtfml.companion.mixin;

import net.minecraft.client.Minecraft;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import wtfml.companion.Companion;
import wtfml.companion.Link;

@Mixin(Minecraft.class)
abstract class MinecraftMixin {
	@Inject(method = "tick", at = @At("HEAD"))
	private void wtfml$tick(CallbackInfo ci) {
		if (Link.enabled()) Companion.tick((Minecraft) (Object) this);
	}
}
