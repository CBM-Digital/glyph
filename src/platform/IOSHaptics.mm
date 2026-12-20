#include "platform/DeviceHaptics.h"
#import <CoreHaptics/CoreHaptics.h>

namespace glyph::platform {

void deviceHaptic(SDL_GameController*, float strength, Uint32 milliseconds) {
  @autoreleasepool {
    static CHHapticEngine* engine;
    static id<CHHapticPatternPlayer> player;
    [player stopAtTime:CHHapticTimeImmediate error:nullptr];
    player = nil;
    if (!milliseconds || !CHHapticEngine.capabilitiesForHardware.supportsHaptics) return;

    if (!engine) {
      engine = [[CHHapticEngine alloc] initAndReturnError:nullptr];
      engine.playsHapticsOnly = YES;
      engine.autoShutdownEnabled = YES;
    }
    // Starting an already running engine is safe and recovers after idle shutdown.
    if (![engine startAndReturnError:nullptr]) {
      engine = nil;
      return;
    }
    auto intensity = [[CHHapticEventParameter alloc]
        initWithParameterID:CHHapticEventParameterIDHapticIntensity value:strength];
    auto event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
        parameters:@[intensity] relativeTime:0 duration:milliseconds / 1000.0];
    auto pattern = [[CHHapticPattern alloc] initWithEvents:@[event] parameters:@[] error:nullptr];
    if (!pattern) return;
    player = [engine createPlayerWithPattern:pattern error:nullptr];
    [player startAtTime:CHHapticTimeImmediate error:nullptr];
  }
}

} // namespace glyph::platform
