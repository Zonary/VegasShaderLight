#pragma once

// 2026-11-02: the project's name and the names the menu shows, in one place. The window IDs after "###" stay fixed, so renaming a
// title here keeps each window's saved position and docking (imgui.ini).
// Vegas Shader Light: a native Direct3D 9 fork of Vegas Shaders 1.1.5. Only the names shown here, the DLL's file name and its
// version resource carry the new name; the runtime files and folders keep the Vegas Shaders names (Paths.h).
namespace Branding {
	constexpr const char* ProductName = "Vegas Shader Light";
	constexpr const char* MenuTitle = "Vegas Shader Light###MainMenu";
	constexpr const char* PresetsTitle = "Presets###PresetManager";
	constexpr const char* LightingTitle = "Lighting###LightingPanel";
	constexpr const char* DevToolsTitle = "Dev Tools###DevTools";
	constexpr const char* AboutTitle = "About Vegas Shader Light###About";
	constexpr const char* AboutMenuItem = "About Vegas Shader Light";	// Help menu
	constexpr const char* InstallCheckTitle = "Install check###InstallCheck";	// 2026-11-03 Help > Install check
	constexpr const char* Version = "1.0";	// keep in step with FILEVERSION / ProductVersion in NewVegasReloaded.rc
	constexpr const char* VersionLabel = "Vegas Shader Light";	// the status bar's version line: "<VersionLabel> <Version>"
	constexpr const wchar_t* ProductNameW = L"Vegas Shader Light";	// message box titles
	constexpr const char* BasedOn = "Vegas Shaders 1.1.5";	// the release this fork starts from
}
