// unitron data extract: a game's data tables as editable C++ from a data manifest and the user's
// ROM (docs/data.md).
#pragma once
#include <string>
#include <vector>

namespace unitron::data {

// `unitron data ARGS...`; returns the exit status.
int cli(const std::vector<std::string>& args);

}  // namespace unitron::data
