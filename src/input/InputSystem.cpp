#include "input/InputSystem.h"

#include <type_traits>
#include <utility>

namespace glyph::input {

void InputSystem::beginFrame() {
  for (auto& [_, state] : buttons_) {
    state.pressed = false;
    state.released = false;
  }
  pointer_.pressed = false;
  pointer_.released = false;
  swipe_ = SwipeDirection::None;
}

void InputSystem::endFrame() {}

void InputSystem::beginTick() {
  activationClick_ = pendingActivationClick_;
  pendingActivationClick_ = false;
  beginFrame();
  for (auto& [action, events] : pendingButtons_) {
    if (events.empty()) continue;
    const bool down = events.front();
    events.pop_front();
    buttons_[action] = ButtonState{down, down, !down};
  }
  if (!pendingPointer_.empty()) {
    const auto event = pendingPointer_.front();
    pendingPointer_.pop_front();
    pointer_.down = event.down;
    pointer_.pressed = event.down;
    pointer_.released = !event.down;
    pointer_.position = event.position;
    swipe_ = event.swipe;
    if (event.down) pointer_.startPosition = event.position;
  } else {
    pointer_.position = physicalPointerPosition_;
  }
}

void InputSystem::clear() {
  // Clearing gameplay controls (including before :suspend) must not change
  // window focus or discard an activation awaiting its first simulation tick.
  InputSystem reset;
  reset.focused_ = focused_;
  reset.pendingActivationClick_ = pendingActivationClick_;
  *this = std::move(reset);
}

void InputSystem::remapActions(const StringInterner& source, StringInterner& destination) {
  auto remap = [&](auto& actions) {
    std::remove_reference_t<decltype(actions)> mapped;
    for (auto& [id, state] : actions)
      mapped.emplace(destination.intern(source.resolve(id)), std::move(state));
    actions.swap(mapped);
  };
  remap(buttons_);
  remap(physicalButtons_);
  remap(pendingButtons_);
  remap(axes_);
}

void InputSystem::setActionDown(StringId action, bool down) {
  auto& state = buttons_[action];
  if (physicalButtons_[action] == down) {
    return;
  }
  physicalButtons_[action] = down;
  pendingButtons_[action].push_back(down);
  state.down = down;
  state.pressed = down;
  state.released = !down;
}

void InputSystem::setAxis(StringId action, float value) { axes_[action] = value; }

void InputSystem::setPointerDown(bool down, Vec2 position) {
  physicalPointerPosition_ = position;
  pointer_.position = position;
  if (physicalPointerDown_ == down) {
    return;
  }
  physicalPointerDown_ = down;
  pendingPointer_.push_back({down, position});
  pointer_.down = down;
  pointer_.pressed = down;
  pointer_.released = !down;
  // An older queued press may have ticked since this contact began.
  if (down) physicalPointerStart_ = position;
  pointer_.startPosition = physicalPointerStart_;
  swipe_ = SwipeDirection::None;
}

void InputSystem::cancelPointer() {
  if (!physicalPointerDown_) return;
  physicalPointerDown_ = false;
  // Discard only the unfinished contact. Earlier completed taps still tick.
  if (!pendingPointer_.empty() && pendingPointer_.back().down) pendingPointer_.pop_back();
  pointer_ = {};
}

void InputSystem::cancelAction(StringId action) {
  if (!physicalButtons_[action]) return;
  physicalButtons_[action] = false;
  auto& pending = pendingButtons_[action];
  if (!pending.empty() && pending.back()) pending.pop_back();
  buttons_[action] = {};
}

void InputSystem::setPointerPosition(Vec2 position) { physicalPointerPosition_ = position; pointer_.position = position; }

void InputSystem::setSwipe(SwipeDirection direction) {
  // SDL recognises a swipe immediately after queuing its release.
  if (!pointer_.released || pendingPointer_.empty() || pendingPointer_.back().down) return;
  pendingPointer_.back().swipe = direction;
  swipe_ = direction;
}

bool InputSystem::pressed(StringId action) const { return button(action).pressed; }

bool InputSystem::held(StringId action) const { return button(action).down; }

bool InputSystem::released(StringId action) const { return button(action).released; }

float InputSystem::axis(StringId action) const {
  auto found = axes_.find(action);
  return found == axes_.end() ? 0.0f : found->second;
}

Vec2 InputSystem::pointerPosition() const { return pointer_.position; }

Vec2 InputSystem::pointerStartPosition() const { return pointer_.startPosition; }

bool InputSystem::pointerPressed() const { return pointer_.pressed; }

bool InputSystem::pointerHeld() const { return pointer_.down; }

bool InputSystem::pointerReleased() const { return pointer_.released; }

bool InputSystem::swipe(SwipeDirection direction) const { return swipe_ == direction; }

ButtonState InputSystem::button(StringId action) const {
  auto found = buttons_.find(action);
  return found == buttons_.end() ? ButtonState{} : found->second;
}

} // namespace glyph::input
