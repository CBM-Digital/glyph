package com.glyph.runtime;

import android.app.PendingIntent;
import android.content.*;
import android.net.Uri;
import android.os.Build;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.view.InputDevice;
import java.io.*;
import java.util.UUID;
import org.libsdl.app.SDLActivity;

public class GlyphActivity extends SDLActivity {
  private static final int PNG_REQUEST = 0x474c;
  private static volatile String selected;
  private volatile int pngStatus = -1;
  private File pendingFile;
  private PendingIntent callback;

  private Vibrator activeVibrator;

  // SDL2's Android joystick driver does not implement GameControllerRumble.
  private Vibrator findVibrator(int vendor, int product) {
    if (vendor >= 0) {
      for (int id : InputDevice.getDeviceIds()) {
        InputDevice device = InputDevice.getDevice(id);
        if (device == null || device.getVendorId() != vendor || device.getProductId() != product ||
            !(device.supportsSource(InputDevice.SOURCE_GAMEPAD) ||
              device.supportsSource(InputDevice.SOURCE_JOYSTICK))) continue;
        Vibrator vibrator = device.getVibrator();
        if (vibrator.hasVibrator()) return vibrator;
      }
    }
    return (Vibrator) getSystemService(VIBRATOR_SERVICE);
  }

  public void haptic(int vendor, int product, float strength, int milliseconds) {
    if (activeVibrator != null) {
      activeVibrator.cancel();
      activeVibrator = null;
    }
    if (milliseconds == 0) return;
    Vibrator vibrator = findVibrator(vendor, product);
    if (vibrator == null || !vibrator.hasVibrator()) return;
    if (Build.VERSION.SDK_INT >= 26) {
      int amplitude = vibrator.hasAmplitudeControl() ? Math.max(1, Math.round(255 * strength))
                                                     : VibrationEffect.DEFAULT_AMPLITUDE;
      vibrator.vibrate(VibrationEffect.createOneShot(milliseconds, amplitude));
    } else {
      vibrator.vibrate(milliseconds);
    }
    activeVibrator = vibrator;
  }

  public static final class Choice extends BroadcastReceiver {
    @Override public void onReceive(Context context, Intent intent) {
      selected = intent.getAction();
    }
  }

  public int canSharePNG() {
    Intent send = new Intent(Intent.ACTION_SEND).setType("image/png");
    return getPackageManager().queryIntentActivities(send, 0).isEmpty() ? 0 : 1;
  }
  public int pollPNG() { return pngStatus; }
  public int sharePNG(byte[] bytes) {
    if (pngStatus == 0) return 0;
    pngStatus = 0;
    runOnUiThread(() -> {
      try {
        File dir = PngProvider.directory(this);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("No cache");
        File[] files = dir.listFiles();
        if (files != null) for (File old : files)
          if (old.lastModified() < System.currentTimeMillis() - 86400000L) old.delete();
        String name = UUID.randomUUID().toString() + ".png";
        pendingFile = new File(dir, name);
        try (FileOutputStream stream = new FileOutputStream(pendingFile)) { stream.write(bytes); }
        Uri uri = new Uri.Builder().scheme("content").authority(getPackageName()+".glyph.png")
            .appendPath(name).build();
        Intent send = new Intent(Intent.ACTION_SEND).setType("image/png")
            .putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        send.setClipData(ClipData.newUri(getContentResolver(), "Image.png", uri));
        selected = null;
        callback = PendingIntent.getBroadcast(this, 0, new Intent(this, Choice.class).setAction(name),
            PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT);
        startActivityForResult(Intent.createChooser(send, null, callback.getIntentSender()), PNG_REQUEST);
      } catch (IOException | RuntimeException e) {
        if (pendingFile != null) pendingFile.delete();
        if (callback != null) callback.cancel();
        pngStatus = -1;
      }
    });
    return 1;
  }

  @Override protected void onActivityResult(int request, int result, Intent data) {
    super.onActivityResult(request, result, data);
    if (request != PNG_REQUEST || pendingFile == null) return;
    // The chooser's callback signals selection, not delivery. A receiver can
    // still be opening the content URI when the chooser activity returns.
    getWindow().getDecorView().postDelayed(() -> {
      boolean handed = pendingFile.getName().equals(selected) || result == RESULT_OK;
      callback.cancel();
      if (!handed) pendingFile.delete();
      pendingFile = null;
      pngStatus = handed ? 1 : 2;
    }, 350);
  }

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
