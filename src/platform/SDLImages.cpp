#include "platform/SDLInternal.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace glyph::platform {

void CaptureTargets::releaseTextures() {
  uploaded.clear();
  for (auto& slot : slots) slot.reset();
  for (auto& stats : slotUse) stats = {};
}

void CaptureTargets::activate(const std::shared_ptr<script::CaptureState>& scene) {
  if (owner == scene) return;
  if (owner) {
    // A stacked scene may resume before it renders again. Keep just its live
    // target. Loaded images and previews can be uploaded again from CPU pixels.
    if (owner->live && owner->pinned >= 0) {
      const auto i = owner->pinned;
      suspended.push_back({owner, std::move(slots[i]), margins[i], slotUse[i]});
    } else if (owner->loaded || !owner->previews.empty()) {
      suspended.push_back({owner, {}, {}});
    }
    owner->presented = -1;
    owner->presentedTag.reset();
    owner->read = {};
    owner->store = nullptr;
    releaseTextures();
  }
  owner = scene;
  std::erase_if(suspended, [&](auto& frame) {
    auto previous = frame.scene.lock();
    if (!previous) return true;
    if (previous != scene) return false;
    if (!scene->live || scene->pinned < 0) return true;
    slots[scene->pinned] = std::move(frame.texture);
    margins[scene->pinned] = frame.margin;
    slotUse[scene->pinned] = frame.usage;
    return true;
  });
}

void CaptureTargets::reset() {
  const auto invalidate = [](const std::shared_ptr<script::CaptureState>& scene) {
    if (!scene) return;
    *scene = {};
    scene->unavailable = scene->error = ":context-lost";
  };
  invalidate(owner);
  for (auto& frame : suspended) invalidate(frame.scene.lock());
  suspended.clear();
  releaseTextures();
  owner.reset();
}

void CaptureTargets::releaseUnusedImages() {
  const auto& state = *owner;
  std::erase_if(uploaded, [&](const auto& entry) {
    return entry.first != state.loaded && !state.previews.contains(entry.first);
  });
}

// Only uploads are disposable. Even a preview from a deleted file or
// superseded capture remains valid through its scene-owned pixel snapshot.
void CaptureTargets::trimPreviews(std::uint64_t limit) {
  if (!owner || uploaded.empty()) return;
  std::uint64_t bytes = 0;
  for (auto& [handle, pixels] : owner->previews)
    if (uploaded.contains(handle)) bytes += pixels.rgba.size();
  while (bytes > limit) {
    auto oldest = uploaded.end();
    for (auto it = uploaded.begin(); it != uploaded.end(); ++it)
      if (owner->previews.contains(it->first) &&
          (oldest == uploaded.end() || it->second.usage.lastUse < oldest->second.usage.lastUse))
        oldest = it;
    bytes -= owner->previews.at(oldest->first).rgba.size();
    uploaded.erase(oldest);
  }
}

SDL_Texture* imageTexture(SDLState& sdl, const std::shared_ptr<script::ImageHandle>& handle) {
  auto& targets = sdl.capture;
  auto& state = *targets.owner;
  if (handle && handle == state.live) {
    targets.slotUse[state.pinned].access(true, sdl.nextPresentation);
    return targets.slots[state.pinned].get();
  }
  auto preview = state.previews.find(handle);
  if (!handle || (handle != state.loaded && preview == state.previews.end())) {
    state.error = ":invalid-image";
    return nullptr;
  }
  auto found = targets.uploaded.find(handle);
  if (found != targets.uploaded.end()) {
    found->second.usage.access(true, sdl.nextPresentation);
    return found->second.get();
  }
  runtime::ResourceUse stats;
  stats.access(false, sdl.nextPresentation);
  auto start = runtime::ResourceUse::Clock::now();
  const auto& pixels = handle == state.loaded ? state.pixels : preview->second;
  auto* texture = SDL_CreateTexture(sdl.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                    pixels.width, pixels.height);
  if (texture && (SDL_UpdateTexture(texture, nullptr, pixels.rgba.data(), pixels.width * 4) ||
                  SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE) ||
                  SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest))) {
    SDL_DestroyTexture(texture);
    texture = nullptr;
  }
  stats.uploadMs = runtime::ResourceUse::elapsed(start);
  if (texture) targets.uploaded.emplace(handle, CaptureTargets::Upload{Texture(texture), stats});
  else state.error = ":unavailable";
  return texture;
}

// Read only on a save request, before the game can release or reuse the slot.
void bindImages(SDLState& sdl, script::VM& vm, profile::ImageStore& store) {
  sdl.capture.activate(vm.capture);
  auto& state = *vm.capture;
  state.supported = SDL_RenderTargetSupported(sdl.renderer);
  state.store = &store;
  state.read = [&sdl, &state](const std::shared_ptr<script::ImageHandle>& handle) -> profile::Pixels {
    if (!handle) return {};
    if (handle == state.loaded) return state.pixels;
    if (handle != state.live || state.pinned < 0 || sdl.capture.owner.get() != &state) return {};
    auto* texture = sdl.capture.slots[state.pinned].get();
    profile::Pixels image;
    if (!texture || SDL_QueryTexture(texture, nullptr, nullptr, &image.width, &image.height))
      throw std::runtime_error(SDL_GetError());
    image.rgba.resize(size_t(image.width) * image.height * 4);
    auto* previous = SDL_GetRenderTarget(sdl.renderer);
    if (SDL_SetRenderTarget(sdl.renderer, texture)) throw std::runtime_error(SDL_GetError());
    int status = SDL_RenderReadPixels(sdl.renderer, nullptr, SDL_PIXELFORMAT_RGBA32,
                                      image.rgba.data(), image.width * 4);
    if (SDL_SetRenderTarget(sdl.renderer, previous) || status) throw std::runtime_error(SDL_GetError());
    return image;
  };
}

} // namespace glyph::platform
