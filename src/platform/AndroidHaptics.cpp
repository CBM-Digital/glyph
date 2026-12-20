#include "platform/DeviceHaptics.h"
#include <jni.h>

namespace glyph::platform {

void deviceHaptic(SDL_GameController* controller, float strength, Uint32 milliseconds) {
  auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
  if (!env) return;
  auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
  if (activity) {
    auto type = env->GetObjectClass(activity);
    auto method = type ? env->GetMethodID(type, "haptic", "(IIFI)V") : nullptr;
    if (method) {
      env->CallVoidMethod(activity, method,
                          controller ? SDL_GameControllerGetVendor(controller) : -1,
                          controller ? SDL_GameControllerGetProduct(controller) : -1,
                          strength, static_cast<jint>(milliseconds));
    }
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
  }
  if (env->ExceptionCheck()) env->ExceptionClear();
}

} // namespace glyph::platform
