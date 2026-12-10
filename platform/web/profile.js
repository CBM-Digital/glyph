// Pass the exact bytes on the heap. A profile can exceed the Wasm stack size.
Module['inspectProfile'] = function (bytes, key, schema) {
  if (!(bytes instanceof Uint8Array) || !bytes.length || bytes.length > 4194304) return "damaged";
  try {
    new TextDecoder("utf-8", {fatal: true}).decode(bytes);
  } catch {
    return "damaged";
  }
  const ptr = _malloc(bytes.length);
  if (!ptr) throw Error("Cannot allocate profile buffer");
  try {
    HEAPU8.set(bytes, ptr);
    return Module['ccall']("glyph_inspect_profile", "string",
      ["number", "number", "string", "number"], [ptr, bytes.length, key, schema]);
  } finally {
    _free(ptr);
  }
};
