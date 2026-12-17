#pragma once
#include <string>
#include <vector>

// 2026-11-02 Vegas Shaders: every file and folder the plugin reads or writes at run time, in one place. The project was New Vegas
// Reloaded; its old names are still read as a fallback, so an install that only copies the new DLL in keeps working:
//   folders      the new one if it exists, else the old one if it exists, else the new one (decided once, logged in one line);
//   plugin files read the new name, else the old one; always write the new name. An old file is never changed or deleted.
//                The settings files (.toml) have no fallback: only the VegasShaders.* names are read (2026-12-17);
//   logs         new folder and names only (a log is only ever written).
// Kept as they were, on purpose: the NVSE plugin name (Main.cpp, mods check for it), the console prefix NVR, the legacy .config
// file's name (only read), settings sections and keys, TESR_* names and the log line tags.
namespace Paths {

	// ---- logs (no fallback) -------------------------------------------------------------------------------------------------
	// A macro as well, so a format string can be built from it at compile time: ".\\" VS_LOGS_FOLDER "\\name_%s.png".
	#define VS_LOGS_FOLDER "VegasShaders-Logs"
	constexpr const char* LogsFolder = VS_LOGS_FOLDER;	// in the game folder
	constexpr const char* LogBaseName = "VegasShaders";	// VegasShaders_<date>.log
	// The old logs folder, only READ: other tools (FNVProbe, the auto-test plugin) still write their own logs there.
	constexpr const char* OldLogsFolder = "NVR-Unofficial-Optimized-Logs";

	// ---- folders, relative to the game folder, with a trailing backslash ------------------------------------------------------
	const char* ShaderRoot();	// Data\Shaders\VegasShaders\        (old: Data\Shaders\NewVegasReloaded\)
	const char* ShadersDir();	// <ShaderRoot>Shaders\ .
	const char* EffectsDir();	// <ShaderRoot>Effects\ .
	const char* ComputeDir();	// <ShaderRoot>Compute\ .
	const char* TextureRoot();	// Data\Textures\VegasShaders\       (old: Data\Textures\NewVegasReloaded\)
	const char* LutDir();		// <TextureRoot>LUTs\ .
	const char* DataRoot();		// Data\VegasShaders\                (old: Data\NVR\): Presets, Variants, Keywords, Skins
	constexpr const char* NewDataRoot = "Data\\VegasShaders\\";
	constexpr const char* OldDataRoot = "Data\\NVR\\";	// PresetManager also takes over files from here (ImportOldData)

	// The two names of the shader folder (2026-11-03: named here for the install check, InstallCheck.h)
	constexpr const char* NewShaderRoot = "Data\\Shaders\\VegasShaders\\";
	constexpr const char* OldShaderRoot = "Data\\Shaders\\NewVegasReloaded\\";

	// The shader folder as messages name it, without the leading "Data\" ("Shaders\VegasShaders\").
	const char* ShaderRootShort();

	// One log line with the folders in use and which of them have the old name. Call once the log is open. Also looks for
	// shader files a New Vegas Reloaded preset put into the old shader folder (CheckOldShaderFiles).
	void LogChoice();

	// 2026-11-02: files users put into the old New Vegas Reloaded places, as their presets' instructions say. Each one taken over
	// (or skipped) adds a short line here; the game's main menu hint and the menu's status bar show them, so it does not look
	// broken. Also logged.
	void AddOldFilesNotice(const char* format, ...);
	const std::vector<std::string>& OldFilesNotices();

	// ---- files in the plugins folder ------------------------------------------------------------------------------------------
	enum class File {
		UserSettings,		// VegasShaders.toml                 (no old name: NewVegasReloaded.dll.toml is not read)
		Defaults,			// VegasShaders.defaults.toml        (no old name)
		MaxQuality,			// VegasShaders.maxquality.toml      (no old name)
		MaxQualityUser,		// VegasShaders.maxquality.user.toml (no old name)
		Materials,			// VegasShaders.materials.txt        (old: NewVegasReloaded.dll.materials.txt)
		ImGuiLayout,		// VegasShaders.imgui.ini            (old: NewVegasReloaded.imgui.ini)
	};
	const char* NewName(File file);
	const char* OldName(File file);	// nullptr for the settings files (no old name)

	// folder ends with a backslash. ReadPath: the new name if that file exists, else the old name if there is one and that file
	// exists, else the new name. (2026-12-17: the settings files have no old name, so they are read under the new name only; the
	// newer-old-file rule of 2026-11-02, a NewVegasReloaded.dll.toml written after ours read over it, went with it.)
	// WritePath: always the new name. OldPathIfRead: the old file's path when ReadPath takes it, else "".
	std::string ReadPath(const std::string& folder, File file);
	std::string WritePath(const std::string& folder, File file);
	std::string OldPathIfRead(const std::string& folder, File file);

	// The game folder (the current folder at first use, without a trailing backslash: common dialogs can change the current
	// folder later), its Data\NVSE\Plugins\ folder, and the folder this DLL was loaded from (usually the same plugins folder).
	const std::string& GameRoot();
	std::string PluginsDir();
	std::string ModuleDir();

	// The legacy settings file of the original New Vegas Reloaded keeps its name; it is only ever read.
	constexpr const char* LegacyConfigFile = "NewVegasReloaded.dll.config";

	// The plugin DLL's file name (Vegas Shader Light), and the names of the builds it replaces (Vegas Shaders, New Vegas Reloaded):
	// one of them in the same plugins folder would load the plugin twice (Main.cpp logs it).
	constexpr const char* DllName = "VegasShaderLight.dll";
	constexpr const char* OldDllNames[] = { "VegasShaders.dll", "NewVegasReloaded.dll" };
	// 2026-11-03: the other-named DLL Main.cpp found next to this one (an old NewVegasReloaded.dll left by an upgrade), full path;
	// empty when there is none. Both load (xNVSE loads every DLL in the folder) and both replace the game's shaders: white or
	// broken objects and ground (three testers, 1.0.1). ImGuiManager shows a large warning while it is set (RenderTwinDllWarning).
	inline std::string TwinDll;
}
