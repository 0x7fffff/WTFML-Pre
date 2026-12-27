package wtfml.companion;

import com.mojang.brigadier.CommandDispatcher;
import com.mojang.brigadier.exceptions.CommandSyntaxException;
import java.util.List;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Options;
import net.minecraft.client.gui.screens.ChatScreen;
import net.minecraft.commands.CommandSourceStack;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.resources.MultiPackResourceManager;
import net.neoforged.api.distmarker.Dist;
import net.neoforged.bus.api.SubscribeEvent;
import net.neoforged.fml.ModList;
import net.neoforged.fml.common.EventBusSubscriber;
import net.neoforged.neoforge.client.ClientHooks;
import net.neoforged.neoforge.client.event.RegisterClientCommandsEvent;
import net.neoforged.neoforge.client.event.ScreenEvent;
import net.neoforged.neoforge.common.NeoForge;
import net.neoforged.neoforge.data.event.GatherDataEvent;
import net.neoforged.neoforge.resource.ResourcePackLoader;

/** 数据生成进程按客户端加载模组但不开窗口，借它跑检查。跑完直接退出，通过才留下记号文件，由 build.gradle 查。 */
@EventBusSubscriber(modid = "wtfml_companion", bus = EventBusSubscriber.Bus.MOD, value = Dist.CLIENT)
final class CheckRun {
	@SubscribeEvent
	static void run(GatherDataEvent event) {
		try {
			var minecraft = Checks.fakeClient();
			Options options = Checks.bare(Options.class);
			options.keyMappings = new KeyMapping[0];
			ClientHooks.onRegisterKeyMappings(options);
			CommandDispatcher<CommandSourceStack> commands = new CommandDispatcher<>();
			NeoForge.EVENT_BUS.start(); // 平时由客户端启动流程打开，没开时事件会被丢掉
			NeoForge.EVENT_BUS.post(new RegisterClientCommandsEvent(commands, null));
			if (Link.enabled()) {
				var file = ModList.get().getModFileById("wtfml_companion");
				Checks.texts(new MultiPackResourceManager(PackType.CLIENT_RESOURCES, List.of(ResourcePackLoader.createPackForMod(file).openPrimary(new net.minecraft.server.packs.PackLocationInfo("test", net.minecraft.network.chat.Component.empty(), net.minecraft.server.packs.repository.PackSource.DEFAULT, java.util.Optional.empty())))));
				Checks.keysRegistered(options);
				Checks.commandCompletes();
				Checks.mismatchedJeiIsIgnored();
				Checks.chineseNamesFollowReload();
				Checks.recipes();
				Checks.wholeChain(minecraft, "neoforge", command -> type(commands, command));
				var chat = Checks.bare(ChatScreen.class);
				NeoForge.EVENT_BUS.post(new ScreenEvent.MouseButtonPressed.Pre(chat, 0, 0, 0));
				Checks.check(!type(commands, "wtf 服务器写的问题"), "点击聊天链接触发的不接");
				NeoForge.EVENT_BUS.post(new ScreenEvent.MouseButtonPressed.Post(chat, 0, 0, 0, true));
				Checks.check(type(commands, "wtf 玩家输入的问题"), "点击之后照常接");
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
