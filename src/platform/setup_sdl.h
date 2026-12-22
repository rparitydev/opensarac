// The setup at the first start (I13, A311): no usable game folder - the player picks it in a folder dialog
#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "core/game_install.h"

namespace sarac {

// Asks with a message box and the system's folder dialog until a folder holds the game (install::adoptGameDir, stored
// as GameDir in the user configuration) or the player quits (nullopt). where / c: what was found and why it is not
// usable; textDir: config/lang (ownTextDir).
std::optional<std::filesystem::path> runSetup(const install::Located& where, const install::Check& c,
                                              const std::filesystem::path& textDir);

}  // namespace sarac
