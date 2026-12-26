// Copyright UE427-AgentBridge Contributors. MIT License.

using UnrealBuildTool;

public class UE427AgentBridge : ModuleRules
{
	public UE427AgentBridge(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"Json"
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"ApplicationCore",
				"AssetRegistry",
				"HTTPServer",
				"ImageWrapper",
				"InputCore",
				"JsonUtilities",
				"LevelEditor",
				"Networking",
				"RenderCore",
				"RHI",
				"Slate",
				"SlateCore",
				"Sockets",
				"UnrealEd"
			}
		);

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PrivateDependencyModuleNames.Add("LiveCoding");
		}
	}
}
