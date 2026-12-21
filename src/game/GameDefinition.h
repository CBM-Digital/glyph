#pragma once

#include "core/Types.h"
#include "script/Value.h"

#include <string>

namespace glyph::game {

struct GameDefinition {
  StringId id = 0;
  std::string title;
  Vec2 logicalSize {};
  int windowScale = 1;
  bool logicalSoftwareFrame = false;
  int profileSchema = 0;
  bool cancelOutsideTouches = false;
  bool consoleDiagnostics = false;
  bool gameHandlesPause = false;

  script::Value initialState;
  script::Value migrateFn;
  script::Value updateFn;
  script::Value viewFn;
  script::Value assetManifest;
};

} // namespace glyph::game
