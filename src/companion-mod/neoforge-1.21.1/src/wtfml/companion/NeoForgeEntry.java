package wtfml.companion;

import net.minecraft.client.Minecraft;
import net.minecraft.commands.CommandSourceStack;
import net.neoforged.api.distmarker.Dist;
import net.neoforged.bus.api.IEventBus;
import net.neoforged.fml.common.Mod;
import net.neoforged.neoforge.client.event.ClientTickEvent;
import net.neoforged.neoforge.client.event.RegisterClientCommandsEvent;
import net.neoforged.neoforge.client.event.RegisterKeyMappingsEvent;
import net.neoforged.neoforge.client.event.ScreenEvent;
import net.neoforged.neoforge.client.settings.KeyConflictContext;
import net.neoforged.neoforge.common.NeoForge;

@Mod(value = "wtfml_companion", dist = Dist.CLIENT)
public final class NeoForgeEntry {
	private static boolean clicking;

	public NeoForgeEntry(IEventBus bus) {
		if (!Link.enabled()) return;
		bus.addListener(RegisterKeyMappingsEvent.class, event -> Companion.KEYS.forEach(key -> {
			key.setKeyConflictContext(KeyConflictContext.IN_GAME);
			event.register(key);
		}));
		NeoForge.EVENT_BUS.addListener(ClientTickEvent.Post.class, event -> {
			clicking = false; // 点击被别的模组取消时没有 Post，在这里兜住
			Companion.tick(Minecraft.getInstance());
		});
		// NeoForge 会把点击聊天链接触发的命令也交给客户端命令。那是服务器写的内容，点击期间不认，照常发给服务器
		NeoForge.EVENT_BUS.addListener(ScreenEvent.MouseButtonPressed.Pre.class, event -> clicking = true);
		NeoForge.EVENT_BUS.addListener(ScreenEvent.MouseButtonPressed.Post.class, event -> clicking = false);
		NeoForge.EVENT_BUS.addListener(RegisterClientCommandsEvent.class,
				event -> event.getDispatcher().register(Companion.<CommandSourceStack>command().requires(source -> !clicking)));
	}
}
