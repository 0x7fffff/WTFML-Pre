package wtfml.companion.mixin;

import java.util.Arrays;
import java.util.stream.Stream;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Options;
import org.spongepowered.asm.mixin.Final;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Mutable;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import wtfml.companion.Companion;
import wtfml.companion.Link;

@Mixin(Options.class)
abstract class OptionsMixin {
	@Mutable @Final @Shadow public KeyMapping[] keyMappings;

	/** 赶在读 options.txt 之前加进去，玩家改过的键位才读得回来；load 会被多次调用，只加一次。 */
	@Inject(method = "load()V", at = @At("HEAD"))
	private void wtfml$addKeys(CallbackInfo ci) {
		if (!Link.enabled() || Arrays.asList(keyMappings).contains(Companion.KEYS.get(0))) return;
		keyMappings = Stream.concat(Arrays.stream(keyMappings), Companion.KEYS.stream()).toArray(KeyMapping[]::new);
	}
}
