#include "settings.hpp"
#include <obs-module.h>
#include <util/bmem.h>
#include <util/platform.h>
#include <memory>

namespace mr
{
static constexpr char SettingsFile[] = "settings.json";

OBSDataAutoRelease loadSettings()
{
    std::unique_ptr<char, decltype(&bfree)> path(obs_module_config_path(SettingsFile), bfree);
    if (!path)
        return {};
    if (!os_file_exists(path.get()))
        return obs_data_create();
    return obs_data_create_from_json_file(path.get());
}

bool saveSettings(obs_data_t *settings)
{
    std::unique_ptr<char, decltype(&bfree)> path(obs_module_config_path(SettingsFile), bfree);
    std::unique_ptr<char, decltype(&bfree)> directory(obs_module_config_path(""), bfree);
    if (!settings || !path || !directory || os_mkdirs(directory.get()) == MKDIR_ERROR)
        return false;
    // The previous file may contain a credential the user just removed.
    return obs_data_save_json_safe(settings, path.get(), "tmp", nullptr);
}
} // namespace mr
