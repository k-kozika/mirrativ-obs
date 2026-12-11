#pragma once
#include <obs.hpp>

namespace mr
{
OBSDataAutoRelease loadSettings();
bool saveSettings(obs_data_t *settings);
} // namespace mr
