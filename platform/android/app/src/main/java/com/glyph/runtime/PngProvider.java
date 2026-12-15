package com.glyph.runtime;

import android.content.*;
import android.database.*;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.*;

// Only one unguessable path component in our own cache. No directory listing,
// write modes, external storage permissions or persistable grants.
public final class PngProvider extends ContentProvider {
  static File directory(Context context) { return new File(context.getCacheDir(), "png-share"); }

  private File image(Uri uri) {
    String name = uri.getLastPathSegment();
    if (uri.getPathSegments().size() != 1 || name == null || !name.matches("[0-9a-f-]{36}[.]png"))
      throw new IllegalArgumentException("Invalid PNG");
    return new File(directory(getContext()), name);
  }
  public boolean onCreate() { return true; }
  public String getType(Uri uri) { return "image/png"; }
  public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
    if (!"r".equals(mode)) throw new FileNotFoundException("Read only");
    return ParcelFileDescriptor.open(image(uri), ParcelFileDescriptor.MODE_READ_ONLY);
  }
  public Cursor query(Uri uri, String[] columns, String selection, String[] args, String order) {
    File file = image(uri);
    if (columns == null) columns = new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
    MatrixCursor result = new MatrixCursor(columns);
    if (file.isFile()) {
      MatrixCursor.RowBuilder row = result.newRow();
      for (String column : columns) {
        if (OpenableColumns.DISPLAY_NAME.equals(column)) row.add("Image.png");
        else if (OpenableColumns.SIZE.equals(column)) row.add(file.length());
        else row.add(null);
      }
    }
    return result;
  }
  public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
  public int update(Uri uri, ContentValues values, String where, String[] args) { throw new UnsupportedOperationException(); }
  public int delete(Uri uri, String where, String[] args) { throw new UnsupportedOperationException(); }
}
