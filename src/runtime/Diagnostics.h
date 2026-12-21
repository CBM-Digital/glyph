#pragma once

#include "runtime/FrameProfile.h"
#include "runtime/Resources.h"
#include <iosfwd>

namespace glyph::runtime {
void writeMemory(std::ostream&, const ProcessMemory&);
void writeInventory(std::ostream&, const Inventory&);
void writeFrame(std::ostream&, const FrameProfiler&, const Inventory&, const Inventory& vmResources);
} // namespace glyph::runtime
