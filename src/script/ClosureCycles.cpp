#include "script/VM.h"

#include <algorithm>
#include <unordered_map>

namespace glyph::script {

// A child closure stored in an ancestor can keep both alive. Count incoming
// references within the candidate graph, including shared collection objects
// exactly once. Any remaining owner (caller, globals, scene state) is a root.
void VM::collectCycles() {
  if (candidates_.empty()) return;
  struct Node {
    long owners;
    std::vector<const void*> edges;
    bool live = false;
  };
  std::unordered_map<const void*, Node> nodes;
  auto visit = [&](auto& self, const std::shared_ptr<Env>& env, const Value* value) -> void {
    const void* key = value ? value->object_.get() : env.get();
    auto [it, fresh] = nodes.try_emplace(key, Node{value ? value->object_.use_count() : env.use_count(), {}});
    if (!fresh) return;
    auto& node = it->second;
    auto scope = [&](const std::shared_ptr<Env>& next) {
      if (!next || !next->parent) return; // Globals are always roots.
      node.edges.push_back(next.get());
      self(self, next, nullptr);
    };
    auto child = [&](const Value& next) {
      if (!next.hasFunction_) return;
      node.edges.push_back(next.object_.get());
      self(self, {}, &next);
    };
    if (!value) {
      scope(env->parent);
      for (const auto& item : env->values) child(item);
    } else if (auto fn = value->function()) {
      scope(fn->closure);
    } else if (auto items = value->vector()) {
      for (const auto& item : *items) child(item);
    } else if (auto items = value->map()) {
      for (const auto& [id, item] : *items) child(item);
    }
  };

  // Pin candidates until all unreachable bindings have been disconnected.
  std::vector<std::shared_ptr<Env>> pins;
  for (const auto& weak : candidates_) {
    if (auto env = weak.lock(); env && !nodes.contains(env.get())) {
      visit(visit, env, nullptr);
      --nodes.at(env.get()).owners; // temporary weak.lock()
      pins.push_back(std::move(env));
    }
  }
  for (const auto& [key, node] : nodes)
    for (auto edge : node.edges) --nodes.at(edge).owners;

  std::vector<const void*> work;
  for (auto& [key, node] : nodes)
    if (node.owners > 0) work.push_back(key);
  while (!work.empty()) {
    auto& node = nodes.at(work.back());
    work.pop_back();
    if (node.live) continue;
    node.live = true;
    work.insert(work.end(), node.edges.begin(), node.edges.end());
  }
  std::erase_if(candidates_, [&](const auto& weak) {
    auto env = weak.lock();
    if (!env || !env->parent) return true;
    if (nodes.at(env.get()).live) return false;
    env->values.clear();
    return true;
  });
}

} // namespace glyph::script
