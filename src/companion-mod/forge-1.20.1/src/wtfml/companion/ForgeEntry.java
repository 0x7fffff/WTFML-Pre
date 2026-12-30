package wtfml.companion;

import net.minecraft.client.Minecraft;
import net.minecraftforge.api.distmarker.Dist;
import net.minecraftforge.client.event.RegisterClientCommandsEvent;
import net.minecraftforge.client.event.RegisterKeyMappingsEvent;
import net.minecraftforge.client.settings.KeyConflictContext;
import net.minecraftforge.common.MinecraftForge;
import net.minecraftforge.event.TickEvent;
import net.minecraftforge.fml.common.Mod;
import net.minecraftforge.fml.javafmlmod.FMLJavaModLoadingContext;
import net.minecraftforge.fml.loading.FMLEnvironment;

@Mod("wtfml_companion")
public final class ForgeEntry {
	public ForgeEntry() {
		if (FMLEnvironment.dist == Dist.CLIENT && Link.enabled()) Client.init();
	}

	/** 单独一层，装到服务端时不会牵出客户端的类。 */
	private static final class Client {
		static void init() {
			FMLJavaModLoadingContext.get().getModEventBus().addListener((RegisterKeyMappingsEvent event) -> Companion.KEYS.forEach(key -> {
				key.setKeyConflictContext(KeyConflictContext.IN_GAME);
				event.register(key);
			}));
			MinecraftForge.EVENT_BUS.addListener((TickEvent.ClientTickEvent event) -> {
				if (event.phase == TickEvent.Phase.END) Companion.tick(Minecraft.getInstance());
			});
			// 点击聊天链接触发的命令在 Forge 1.20.1 上不经过客户端命令，不用另外区分
			MinecraftForge.EVENT_BUS.addListener((RegisterClientCommandsEvent event) -> event.getDispatcher().register(Companion.command()));
		}
	}
}
