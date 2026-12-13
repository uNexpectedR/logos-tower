#pragma once
#include <functional>
#include <memory>
#include "claimer.h"
#include "host.h"

namespace tower {
std::unique_ptr<gk::Host> makeHost(std::function<std::string()> dataDir = nullptr,
                                   std::function<std::unique_ptr<gk::ScoreTransport>()> transport = nullptr,
                                   std::function<std::unique_ptr<gk::Claimer>()> claimer = nullptr);
}
