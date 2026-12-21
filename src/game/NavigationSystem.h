#pragma once

#include <optional>
#include <span>
#include <string>
#include <utility>

namespace glyph::game {

enum class NavigationCommandType {
  Push,
  Pop
};

struct NavigationCommand {
  NavigationCommandType type = NavigationCommandType::Push;
  std::string target;
};

class NavigationSystem {
public:
  void push(std::string target) { request({NavigationCommandType::Push, std::move(target)}); }
  void pop() { request({NavigationCommandType::Pop, ""}); }
  void clear() {
    pending_.reset();
    conflict_ = false;
  }

  bool conflict() const { return conflict_; }
  std::span<const NavigationCommand> commands() const {
    if (!pending_) return {};
    return {&*pending_, 1};
  }

private:
  void request(NavigationCommand command) {
    if (pending_) conflict_ = true;
    else pending_ = std::move(command);
  }

  std::optional<NavigationCommand> pending_;
  bool conflict_ = false;
};

} // namespace glyph::game
