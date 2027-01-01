#pragma once

#include <string>
#include <vector>
#include <filesystem>

namespace EnginePlatform {

class PlatformUtils {
public:
    // Get canonical user documents path
    static std::string GetDocumentsDirectory();

    // Get user save/config path for STEAMUSER directory
    static std::string GetEngineUserDirectory();

#if defined(_WIN32)
    // Documents/Idontknow/STEAMUSER, shared by all projects.
    static std::filesystem::path GetSharedUserDirectory();
#endif

    // Show platform alert/dialog box
    static void ShowAlert(const std::string& title, const std::string& message, bool isError = false);

    // Platform debug logging
    static void LogMessage(const std::string& message);

    // Open URL in default system browser
    static void OpenURL(const std::string& url);

    // Get the root directory of the project (e.g. <engine>)
    static std::string GetProjectRootDir();

    // Get the canonical Content root directory (e.g. <engine>/src/Content)
    static std::string GetContentRoot();

    // Resolve a path relative to Content root (e.g. "Prefabs" -> "<engine>/src/Content/Prefabs")
    static std::string ResolveContentPath(const std::string& subpath = "");
};

} // namespace EnginePlatform
