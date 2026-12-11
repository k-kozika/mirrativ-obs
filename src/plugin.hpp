#pragma once
#include "network/session.hpp"
#include <obs-module.h>
#include <memory>
#include <mutex>
#include <optional>

namespace mr
{
inline constexpr char ServiceId[] = "mirrativ_service", OutputId[] = "mirrativ_mr_output";
struct State {
    std::mutex mutex;
    std::optional<Session> prepared;
    std::shared_ptr<const Session> commentSession;
    Quality selected;
    QString status;
    bool running = false;
};
State &state();
void status(QString);
void registerOutput();
void encoderSettings(const Quality &, obs_data_t *video, obs_data_t *audio);
} // namespace mr
