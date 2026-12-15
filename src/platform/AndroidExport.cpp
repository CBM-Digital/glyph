#include "media/PngExport.h"
#include <SDL.h>
#include <jni.h>

namespace glyph::platform {
namespace {
int invoke(const char* name, const profile::Bytes* bytes = nullptr) {
  auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
  if (!env || env->PushLocalFrame(8) != JNI_OK) return -1;
  int result = -1;
  auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
  if (activity) {
    auto type = env->GetObjectClass(activity);
    auto method = env->GetMethodID(type, name, bytes ? "([B)I" : "()I");
    if (method && bytes) {
      auto data = env->NewByteArray(jsize(bytes->size()));
      if (data) {
        env->SetByteArrayRegion(data, 0, jsize(bytes->size()), reinterpret_cast<const jbyte*>(bytes->data()));
        if (!env->ExceptionCheck()) result = env->CallIntMethod(activity, method, data);
      }
    } else if (method) result = env->CallIntMethod(activity, method);
  }
  if (env->ExceptionCheck()) { env->ExceptionClear(); result = -1; }
  env->PopLocalFrame(nullptr);
  return result;
}
}
bool androidCanShare() { return invoke("canSharePNG") == 1; }
void androidShare(const profile::Bytes& bytes, media::Transfer& done) {
  if (invoke("sharePNG", &bytes) != 1) done.result = media::Result::Failed;
}
void androidPoll(media::Transfer& done) {
  if (done.result != media::Result::Busy) return;
  switch (invoke("pollPNG")) {
    case 0: break;
    case 1: done.result = media::Result::HandedOff; break;
    case 2: done.result = media::Result::Cancelled; break;
    default: done.result = media::Result::Failed;
  }
}
}
