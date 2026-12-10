// Fetch the whole bundle before mounting it so failed requests cannot race a retry scene.
Module['loadBundle'] = async function (selected, expected = {}) {
  function relativeFile(path) {
    return typeof path === "string" && !/[\\\u0000]/.test(path) &&
      path.split("/").every(part => part && part !== "." && part !== "..");
  }

  async function read(url, format) {
    try {
      const response = await fetch(url, {cache: "no-cache"});
      if (!response.ok) throw Error("HTTP " + response.status);
      return await response[format]();
    } catch (error) {
      throw Error(url + " — " + error.message);
    }
  }

  const url = new URL(selected, location.href);
  const manifest = await read(url, "json");
  if (!manifest || typeof manifest.id !== "string" || !/^[A-Za-z0-9_-]+$/.test(manifest.id) ||
      !Array.isArray(manifest.files) || !manifest.files.every(relativeFile)) {
    throw Error("Invalid game manifest at " + url);
  }
  if (!relativeFile(manifest.entry) || !manifest.entry.endsWith(".glyph") ||
      !manifest.files.includes(manifest.entry)) {
    throw Error("Missing or invalid entry " + manifest.entry + " in " + url);
  }
  if ((expected.id && manifest.id !== expected.id) ||
      (expected.entry && manifest.entry !== expected.entry) ||
      new Set(manifest.files).size !== manifest.files.length)
    throw Error("Unexpected game manifest at " + url);
  const files = await Promise.all(manifest.files.map(async path => {
    const fileURL = new URL("./" + path.split("/").map(encodeURIComponent).join("/"), url);
    return [path, new Uint8Array(await read(fileURL, "arrayBuffer"))];
  }));
  for (const [path, bytes] of files) {
    const target = "/game/" + path;
    Module.FS.mkdirTree(target.slice(0, target.lastIndexOf("/")));
    Module.FS.writeFile(target, bytes);
  }
  return manifest;
};

Module['startGame'] = function (entry, profile) {
  // An entry can write a profile and then fail during evaluation. Publish
  // startup writes only once the session has initialized successfully.
  const save = Module.saveProgress;
  let dirty = false;
  Module.saveProgress = () => { dirty = true; };
  try {
    if (!Module.ccall("glyph_start", "number", ["string", "string"], [entry, profile]))
      return false;
  } finally {
    Module.saveProgress = save;
  }
  Module.installLifecycle();
  if (dirty) save();
  return true;
};
