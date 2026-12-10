package com.glyph.runtime;

import org.libsdl.app.SDLActivity;

public class GlyphActivity extends SDLActivity {
  @Override
  protected String[] getArguments() {
    return new String[] {BuildConfig.GLYPH_ROOT, BuildConfig.GLYPH_ENTRY};
  }

  @Override
  public void onBackPressed() {
    if (!BuildConfig.GLYPH_BACK_PAUSES) {
      super.onBackPressed();
      return;
    }
    // Gesture navigation can invoke the activity without sending SDL a key.
    onNativeKeyDown(android.view.KeyEvent.KEYCODE_ESCAPE);
    onNativeKeyUp(android.view.KeyEvent.KEYCODE_ESCAPE);
  }

  @Override
  protected String[] getLibraries() {
    return new String[] {"SDL2", "glyph"};
  }
}
