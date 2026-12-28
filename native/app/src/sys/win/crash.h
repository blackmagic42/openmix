// What is left of a crash, to find its cause (owner: app).
#pragma once

#include <string>

namespace omapp::win {

// From now on a crash writes crash-<date>.dmp in this folder, and a line in its log.
void watchCrashes(const std::string& folder);

}  // namespace omapp::win
