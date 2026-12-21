#include "platform/SDLInternal.h"

namespace glyph::platform {
namespace {
// Query the owner at snapshot time. No retained handles or event history.
void texture(runtime::Inventory& result, const Texture& owner, std::string kind, std::string id,
             const runtime::ResourceUse& stats) {
  if (!owner) return;
  auto& row = result.emplace_back(std::move(kind), std::move(id));
  row.usage = stats;
  if (!SDL_QueryTexture(owner.get(), nullptr, nullptr, &row.width, &row.height))
    row.textureBytes = std::uint64_t(row.width) * row.height * 4;
}

template<class Map, class Key>
std::optional<runtime::ResourceUse> usage(const Map& map, const Key& key) {
  if (auto it = map.find(key); it != map.end()) return it->second;
  return {};
}
} // namespace

void CaptureTargets::inventory(runtime::Inventory& result) const {
  for (int i = 0; i < 2; ++i) texture(result, slots[i], "capture", std::to_string(i), slotUse[i]);
  int index = 0;
  std::map<const script::ImageHandle*, int> ids;
  auto pixels = [&](const script::CaptureState& scene, bool active) {
    auto add = [&](const auto& handle, const profile::Pixels& image, const char* kind) {
      auto& row = result.emplace_back(kind, std::to_string(++index), image.width, image.height);
      row.decodedBytes = image.rgba.size();
      if (image.decodeMs) {
        row.usage.emplace().decodeMs = image.decodeMs;
        row.usage->cacheAvailable = false;
      }
      if (active) ids[handle.get()] = index;
    };
    if (scene.loaded) add(scene.loaded, scene.pixels, "image");
    for (auto& [handle, preview] : scene.previews) add(handle, preview, "preview");
  };
  if (owner) pixels(*owner, true);
  for (auto& [handle, upload] : uploaded) {
    auto [id, inserted] = ids.try_emplace(handle.get(), index + 1);
    if (inserted) ++index;
    texture(result, upload.texture, "image_upload", std::to_string(id->second), upload.usage);
  }
  for (auto& frame : suspended) {
    texture(result, frame.texture, "suspended", std::to_string(++index), frame.usage);
    if (auto scene = frame.scene.lock()) pixels(*scene, false);
  }
}

runtime::Inventory SDLState::inventory() const {
  runtime::Inventory result;
  for (auto& [name, asset] : resources.textures) {
    auto id = std::to_string(name);
    auto& row = result.emplace_back("sprite", id, asset.w, asset.h);
    row.decodedBytes = asset.pixels.size() * sizeof(Uint32);
    row.textureBytes = asset.texture ? std::uint64_t(asset.w) * asset.h * 4 : 0;
    row.usage = asset.base;
    if (asset.filtered || asset.variant.lastUse) {
      auto& filter = result.emplace_back("filter", id, asset.w, asset.h);
      filter.textureBytes = asset.filtered ? std::uint64_t(asset.w) * asset.h * 4 : 0;
      filter.usage = asset.variant;
    }
  }
  auto& lights = resources.lighting;
  texture(result, lights.map, "target", "lighting", lights.mapUse);
  texture(result, lights.radial, "mask", "radial", lights.radialUse);
  for (auto& mask : lights.masks) texture(result, mask.texture, "mask", std::to_string(mask.size), mask.usage);
  texture(result, resources.softwareFrame, "target", "software", resources.softwareUse);
  for (auto& label : resources.text.labels)
    texture(result, label.texture, "text", std::to_string(label.font), label.usage);
  capture.inventory(result);
  for (auto& [name, clip] : output.queuedAssets) {
    auto& row = result.emplace_back("pcm", std::to_string(name));
    row.pcmBytes = clip.samples.size() * sizeof(float);
    row.usage = usage(output.usage, name);
  }
#if GLYPH_HAS_SDL_MIXER
  for (auto& [name, chunk] : output.chunks) {
    if (!chunk) continue;
    auto& row = result.emplace_back("pcm", std::to_string(name));
    row.pcmBytes = chunk->alen;
    row.usage = usage(output.usage, name);
  }
  for (auto& [key, chunk] : output.pitched) {
    auto& row = result.emplace_back("pitch", std::to_string(key.first) + "/" + std::to_string(key.second));
    row.pcmBytes = chunk->alen;
    row.usage = usage(output.pitchUse, key);
  }
  for (auto& [id, chunk] : output.finishingSounds)
    result.emplace_back("finishing", id).pcmBytes = chunk->alen;
  for (auto& [name, track] : output.tracks)
    result.emplace_back("stream", std::to_string(name)).usage = usage(output.usage, name);
#endif
  return result;
}
} // namespace glyph::platform
