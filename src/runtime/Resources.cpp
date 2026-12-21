#include "runtime/Resources.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten/heap.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <fstream>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#endif

namespace glyph::runtime {
ProcessMemory processMemory() {
  ProcessMemory memory;
#if defined(__EMSCRIPTEN__)
  memory.wasmCapacity = emscripten_get_heap_size();
#elif defined(__APPLE__)
  task_vm_info_data_t info{};
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
    memory.rss = info.resident_size;
    if (count >= TASK_VM_INFO_REV1_COUNT) memory.footprint = info.phys_footprint;
  }
#elif defined(__linux__)
  std::uint64_t total, resident;
  auto page = sysconf(_SC_PAGESIZE);
  if (page > 0 && (std::ifstream("/proc/self/statm") >> total >> resident)) memory.rss = resident * page;
#elif defined(_WIN32)
  PROCESS_MEMORY_COUNTERS info{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &info, sizeof(info))) memory.rss = info.WorkingSetSize;
#endif
  return memory;
}
} // namespace glyph::runtime
