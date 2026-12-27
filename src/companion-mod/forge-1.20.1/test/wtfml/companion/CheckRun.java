package wtfml.companion;

import com.mojang.brigadier.CommandDispatcher;
import com.mojang.brigadier.exceptions.CommandSyntaxException;
import java.util.List;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Options;
import net.minecraft.commands.CommandSourceStack;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.resources.MultiPackResourceManager;
import net.minecraft.server.packs.repository.Pack;
import net.minecraft.server.packs.repository.PackSource;
import net.minecraft.network.chat.Component;
import net.minecraftforge.api.distmarker.Dist;
import net.minecraftforge.client.event.RegisterClientCommandsEvent;
import net.minecraftforge.client.event.RegisterKeyMappingsEvent;
import net.minecraftforge.common.MinecraftForge;
import net.minecraftforge.data.event.GatherDataEvent;
import net.minecraftforge.eventbus.api.SubscribeEvent;
import net.minecraftforge.fml.ModList;
import net.minecraftforge.fml.ModLoader;
import net.minecraftforge.fml.common.Mod;
import net.minecraftforge.resource.ResourcePackLoader;

/** 数据生成进程按客户端加载模组但不开窗口，借它跑检查。跑完直接退出，通过才留下记号文件，由 build.gradle 查。 */
@Mod.EventBusSubscriber(modid = "wtfml_companion", bus = Mod.EventBusSubscriber.Bus.MOD, value = Dist.CLIENT)
final class CheckRun {
	@SubscribeEvent
	static void run(GatherDataEvent event) {
		try {
			var minecraft = Checks.fakeClient();
			Options options = Checks.bare(Options.class);
			options.keyMappings = new KeyMapping[0];
			ModLoader.get().postEvent(new RegisterKeyMappingsEvent(options));
			CommandDispatcher<CommandSourceStack> commands = new CommandDispatcher<>();
			MinecraftForge.EVENT_BUS.start(); // 平时由客户端启动流程打开，没开时事件会被丢掉
			MinecraftForge.EVENT_BUS.post(new RegisterClientCommandsEvent(commands, null));
			if (Link.enabled()) {
				var file = ModList.get().getModFileById("wtfml_companion");
				Checks.texts(new MultiPackResourceManager(PackType.CLIENT_RESOURCES, List.of(ResourcePackLoader.createPackForMod(file))));
				Checks.keysRegistered(options);
				Checks.commandCompletes();
				Checks.mismatchedJeiIsIgnored();
				Checks.chineseNamesFollowReload();
				Checks.recipes();
				Checks.wholeChain(minecraft, "forge", command -> type(commands, command));
				var pack = ResourcePackLoader.createPackForMod(file);
				Checks.check(Pack.readMetaAndCreate("test", Component.empty(), false, id -> pack, PackType.CLIENT_RESOURCES, Pack.Position.BOTTOM, PackSource.DEFAULT) != null, "没有 pack.mcmeta 时进游戏会弹警告");
			} else {
				Checks.check(options.keyMappings.length == 0 && !type(commands, "wtf 活塞怎么做"), "不是启动器带起来的就什么都不做");
				Checks.nothingRegistered();
			}
			java.nio.file.Files.writeString(java.nio.file.Path.of(System.getProperty("companion.passed")), "ok");
			Runtime.getRuntime().halt(0);
		} catch (Throwable e) {
			e.printStackTrace();
			Runtime.getRuntime().halt(1);
		}
	}

	/** 和 ClientCommandHandler 一样：不认得的命令才放行给服务器。 */
	private static boolean type(CommandDispatcher<CommandSourceStack> commands, String command) {
		try {
			commands.execute(command, null);
			return true;
		} catch (CommandSyntaxException e) {
			return false;
		}
	}
}
