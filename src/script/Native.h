#pragma once
#include <ctime>
#include <functional>

namespace glyph::script {

class VM;

void installClock(VM& vm, std::function<std::time_t()> now, bool utc = false);
void registerCoreNatives(VM& vm);

} // namespace glyph::script
