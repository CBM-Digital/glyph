#include "runtime/Diagnostics.h"

#include <iomanip>
#include <ostream>

namespace glyph::runtime {
namespace {
template<class T> void number(std::ostream& out, const std::optional<T>& value) {
  if (value) out << *value;
  else out << "null";
}
} // namespace

void writeMemory(std::ostream& out, const ProcessMemory& memory) {
  out << R"({"rss_bytes":)";
  number(out, memory.rss);
  out << R"(,"physical_footprint_bytes":)";
  number(out, memory.footprint);
  out << R"(,"wasm_heap_capacity_bytes":)";
  number(out, memory.wasmCapacity);
  out << '}';
}

void writeInventory(std::ostream& out, const Inventory& inventory) {
  out << '[';
  bool first = true;
  for (auto& row : inventory) {
    if (!first) out << ',';
    first = false;
    // IDs are numeric scene IDs or fixed internal names. Never emit label text.
    out << R"({"kind":)" << std::quoted(row.kind) << R"(,"id":)" << std::quoted(row.id)
        << R"(,"width":)";
    if (row.width) out << row.width;
    else out << "null";
    out << R"(,"height":)";
    if (row.height) out << row.height;
    else out << "null";
    out << R"(,"decoded_bytes":)";
    number(out, row.decodedBytes);
    out << R"(,"estimated_texture_bytes":)";
    number(out, row.textureBytes);
    out << R"(,"pcm_bytes":)";
    number(out, row.pcmBytes);
    out << R"(,"usage":)";
    if (row.usage) {
      auto& use = *row.usage;
      if (use.cacheAvailable) {
        out << R"({"hits":)" << use.hits << R"(,"misses":)" << use.misses
            << R"(,"evictions":)" << use.evictions;
      } else out << R"({"hits":null,"misses":null,"evictions":null)";
      out << R"(,"last_use_frame":)";
      number(out, use.lastUse);
      out << R"(,"decode_ms":)";
      number(out, use.decodeMs);
      out << R"(,"upload_ms":)";
      number(out, use.uploadMs);
      out << '}';
    } else out << "null";
    out << '}';
  }
  out << ']';
}

void writeFrame(std::ostream& out, const FrameProfiler& profiler, const Inventory& inventory,
                const Inventory& vmResources) {
  auto& p = profiler.last;
  out << R"({"frame":)" << p.presentations << R"(,"interval_ms":)";
  if (profiler.size()) out << p.intervalMs;
  else out << "null";
  out << R"(,"p95_ms":)";
  if (profiler.size()) out << profiler.p95();
  else out << "null";
  out << R"(,"ticks":)" << p.ticks << R"(,"steps":)" << p.steps << R"(,"slots":)" << p.slots
      << R"(,"commands":)" << p.commands << R"(,"command_capacity_bytes":)" << p.commandCapacityBytes
      << R"(,"update_ms":)" << p.update << R"(,"view_ms":)" << p.view << R"(,"compile_ms":)" << p.compile
      << R"(,"draw_ms":)" << p.draw << R"(,"present_ms":)" << p.present
      << R"(,"presentations":)" << p.presentations;
  if (p.textAvailable) {
    out << R"(,"text_hits":)" << p.textHits << R"(,"text_misses":)" << p.textMisses
        << R"(,"text_evictions":)" << p.textEvictions << R"(,"text_bytes":)" << p.textBytes;
  } else out << R"(,"text_hits":null,"text_misses":null,"text_evictions":null,"text_bytes":null)";
  out << R"(,"memory":)";
  writeMemory(out, profiler.memory);
  out << R"(,"vm_resources":)";
  writeInventory(out, vmResources);
  out << R"(,"resources":)";
  writeInventory(out, inventory);
  out << "}\n";
}
} // namespace glyph::runtime
