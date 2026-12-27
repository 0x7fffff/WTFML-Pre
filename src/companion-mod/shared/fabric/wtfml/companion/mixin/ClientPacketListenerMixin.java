package wtfml.companion.mixin;

import com.mojang.brigadier.CommandDispatcher;
import net.minecraft.client.multiplayer.ClientPacketListener;
import net.minecraft.network.protocol.game.ClientboundCommandsPacket;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.Shadow;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import wtfml.companion.Companion;
import wtfml.companion.Link;

@Mixin(value = ClientPacketListener.class, priority = 900) // 排在 Fabric API 的客户端命令前面
abstract class ClientPacketListenerMixin {
	@SuppressWarnings("rawtypes") // 泛型参数各版本不同，擦除后一样
	@Shadow private CommandDispatcher commands;

	/** 只为补全和不标红；真正的处理在 sendCommand。 */
	@SuppressWarnings("unchecked")
	@Inject(method = "handleCommands", at = @At("RETURN"))
	private void wtfml$suggest(ClientboundCommandsPacket packet, CallbackInfo ci) {
		if (Link.enabled()) commands.register(Companion.command());
	}

	/** 只拦玩家自己在聊天栏输入的。点击聊天链接、告示牌触发的命令走别的方法，内容由服务器定，故意不接，免得服务器替玩家提问。 */
	@Inject(method = "sendCommand", at = @At("HEAD"), cancellable = true)
	private void wtfml$intercept(String command, CallbackInfo ci) {
		if (Link.enabled() && Companion.handleCommand(command)) ci.cancel();
	}
}
